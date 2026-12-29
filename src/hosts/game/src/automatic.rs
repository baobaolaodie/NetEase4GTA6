//! Keep the player station out of automatic picks without retuning existing receivers.
//! Picker semantics for GTA VI 1.0.2.1 follow kunaiss/GTA-6-Custom-Radio-Station v2.0.4 (src/world_mix.cpp).
use crate::{hook, probe, setup};
use std::sync::{Mutex, atomic::{AtomicUsize, Ordering}};

const ANY: u32 = 0xebe23568;
static GENRE: AtomicUsize = AtomicUsize::new(0);
static LIST: AtomicUsize = AtomicUsize::new(0);
static HASH: AtomicUsize = AtomicUsize::new(0);
static REJECTED: AtomicUsize = AtomicUsize::new(0);
static EXHAUSTED: AtomicUsize = AtomicUsize::new(0);

// An explicit station lookup is also used to restore the wheel selection.
// Never turn it into a random choice, even after the player changes cars.
fn choose(automatic: bool, mut draw: impl FnMut() -> usize) -> usize {
    let first = draw();
    if !automatic || first == 0 || first != setup::CLONE.load(Ordering::Acquire) { return first; }
    REJECTED.fetch_add(1, Ordering::Relaxed);
    for _ in 0..8 {
        let next = draw();
        if next != first { return next; }
    }
    // A deterministic list must not loop forever or assign our station.
    EXHAUSTED.fetch_add(1, Ordering::Relaxed);
    0
}

unsafe extern "system" fn genre(radio: usize, kind: usize) -> usize {
    let draw: unsafe extern "system" fn(usize, usize) -> usize = std::mem::transmute(GENRE.load(Ordering::Acquire));
    choose(true, || draw(radio, kind))
}

unsafe extern "system" fn list(radio: usize, entries: usize, flag: usize) -> usize {
    let draw: unsafe extern "system" fn(usize, usize, usize) -> usize = std::mem::transmute(LIST.load(Ordering::Acquire));
    choose(true, || draw(radio, entries, flag))
}

unsafe extern "system" fn by_hash(radio: usize, hash: u32) -> usize {
    let draw: unsafe extern "system" fn(usize, u32) -> usize = std::mem::transmute(HASH.load(Ordering::Acquire));
    choose(hash == ANY, || draw(radio, hash))
}

pub fn report() {
    let rejected = REJECTED.swap(0, Ordering::Relaxed);
    let exhausted = EXHAUSTED.swap(0, Ordering::Relaxed);
    if rejected != 0 || exhausted != 0 {
        crate::log(&format!("auto picks: excluded {rejected}, no alternative {exhausted}"));
    }
}

pub unsafe fn install(image: usize, size: usize) -> Result<(), String> {
    let sites: [(usize, &[u8], usize, &AtomicUsize); 3] = [
        (0x195f6c0, &[0x41,0x57,0x41,0x56,0x56], genre as *const () as usize, &GENRE),
        (0x7af4e0, &[0x55,0x41,0x57,0x41,0x56], list as *const () as usize, &LIST),
        (0x9c9040, &[0x56,0x48,0x83,0xec,0x20], by_hash as *const () as usize, &HASH),
    ];
    // Verify all three before touching the first; never publish an unfiltered station.
    for (offset, expected, _, _) in sites {
        if offset + expected.len() > size || !probe::readable(image + offset, expected.len())
            || std::slice::from_raw_parts((image + offset) as *const u8, expected.len()) != expected {
            return Err(format!("automatic station picker unavailable at {offset:#x}"));
        }
    }
    let mut at = hook::near_page(image).ok_or("no space for automatic station filters")?;
    let patches = Mutex::new(Vec::new());
    for (offset, expected, handler, original) in sites {
        if let Err(e) = hook::detour(&mut at, image + offset, expected, handler, false, original, &patches) {
            hook::undo_detours(&patches);
            return Err(format!("automatic station filter: {e}"));
        }
    }
    Ok(())
}

#[cfg(feature = "offline")]
pub unsafe fn check(station: usize, original: usize) -> bool {
    // Exercise the production adapters against synthetic game responses.
    unsafe extern "system" fn fake_genre(_: usize, kind: usize) -> usize { kind }
    unsafe extern "system" fn fake_list(_: usize, entries: usize, flag: usize) -> usize {
        if flag == 1 { entries } else { 0 }
    }
    unsafe extern "system" fn fake_lookup(radio: usize, _: u32) -> usize { radio }
    GENRE.store(fake_genre as *const () as usize, Ordering::Release);
    LIST.store(fake_list as *const () as usize, Ordering::Release);
    HASH.store(fake_lookup as *const () as usize, Ordering::Release);
    let mut draws = [station, station, original].into_iter();
    let rerolled = choose(true, || draws.next().unwrap_or(0));
    rerolled == original
        && genre(0, station) == 0 && genre(0, original) == original
        && list(0, station, 1) == 0 && list(0, original, 1) == original
        && by_hash(station, ANY) == 0 && by_hash(original, ANY) == original
        && by_hash(station, setup::RC_HASH) == station
}
