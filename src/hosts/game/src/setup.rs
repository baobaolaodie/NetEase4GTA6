// Adapted from c4k3ss/GTA-VI-Spotify-Radio v0.3.5 (MIT); see ../LICENSE.
//! Step 2: the v1 recipe in-process. Clone an idle wheel station (VCRR by default) into our own page as the "Spotify"
//! station, and give it a wheel row of its own. What the clone's music streams do is silence.rs's and inject.rs's
//! business.
//! The row: the wheel's UI table (radio object +8, rows {u32 hash, u32 text key, u64 icon key, u32, u32}, u16 count at
//! +0x10) is full (count = capacity) and holds no spare row; its two off-wheel rows belong to unlockable stations. The
//! table has one reader (watched 2026-12-14, wheel and save load): the wheel's script native image+0x4bf49f0 ->
//! 0x4c07e20 -> the scan image+0x2462970 `(rows, u16 count, hash, out)`, which copies the row with that hash into `out`
//! or, with none, only sets the text key to a default. We replace that scan (hook::replace) with the same scan plus our
//! row, kept in a page of ours: {our hash, our name key, our icon key}. Nothing of the game's table is written. Without
//! the row (unloaded) the clone shows no name and no icon on the wheel, nothing worse (tested 2026-12-14).
use crate::game::*;
use crate::{hook, log};
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::Mutex;
use windows_sys::Win32::System::Memory::{VirtualAlloc, MEM_COMMIT, MEM_RESERVE, PAGE_READWRITE};

pub const RC_HASH: u32 = 0x0a757bec; // netease_radio
pub const TEMPLATE: u32 = 0xa7e557a1;  // VCRR
pub const NAME_KEY: u32 = 0x99022a29; // netease_station_name
pub const ST_SIZE: usize = 0x670; pub const AS_OFF: usize = 0x700; pub const AS_MAX: usize = 0x400; pub const ST_SLOT: usize = 0x61c;
pub const O_TAB: usize = 0x8; pub const O_TAB_CNT: usize = 0x10;
pub const NAME_MAX: usize = 0x100; pub const NAME_OFF: usize = 0xe00; // label buffer inside the clone page (radio_link.py writes it too)
/// The UI table's row scan: its size and the SHA-256 of all its bytes (hook::replace checks every one).
pub const FN_ROW_SCAN: usize = 0x2462970;
const ROW_SCAN_LEN: usize = 57;
const ROW_SCAN_SHA256: [u8; 32] = [
    0x81, 0x87, 0xfc, 0xb2, 0x7a, 0xb6, 0x36, 0x5e, 0xae, 0xa9, 0x49, 0xd1, 0x4f, 0xff, 0x4b, 0x4c,
    0xb2, 0x1c, 0xac, 0x55, 0x91, 0xd4, 0xe3, 0x3e, 0xa7, 0x4e, 0x57, 0x93, 0x1b, 0xc3, 0xbb, 0x34];
/// The text key the scan gives a hash with no row.
const NO_TEXT: u32 = 0xa4cb4487;
const ROW_SIZE: usize = 0x18;

pub static CLONE: AtomicUsize = AtomicUsize::new(0);
/// The template station (VCRR) the clone was made from.
pub static TEMPLATE_AT: AtomicUsize = AtomicUsize::new(0);
/// Our row (in a page of ours, never freed: the wheel copies from it, it never keeps the address, but nothing dangles
/// either way).
static ROW: AtomicUsize = AtomicUsize::new(0);
static ROW_IN: AtomicBool = AtomicBool::new(false);
static PATCHES: Mutex<Vec<(usize, Vec<u8>, Vec<u8>)>> = Mutex::new(Vec::new());

#[inline] unsafe fn wq(a: usize, v: usize) { core::ptr::write_unaligned(a as *mut usize, v) }
#[inline] unsafe fn wd(a: usize, v: u32) { core::ptr::write_unaligned(a as *mut u32, v) }

fn find_in_list(r: usize, hash: u32) -> Option<(usize, usize)> {
    let n = station_count(r) as usize;
    (0..n).map(|i| (i, station_at(r, i))).find(|&(_, s)| s != 0 && station_hash(s) == hash)
}

// ---- read-only readiness checks (loaded by larp at process start from Larp\mods\: wait until these hold) ----

/// The station list is filled and holds our clone, or the template in the layout add_station expects.
pub unsafe fn template_ready(r: usize) -> bool {
    let count = station_count(r) as usize; let wheel = wheel_count(r) as usize;
    if !(100..255).contains(&count) || !(20..=24).contains(&wheel) { return false; }
    if find_in_list(r, RC_HASH).is_some() { return true; }
    match find_in_list(r, TEMPLATE) {
        Some((_, tpl)) => rq(tpl) == tpl && rq(tpl + 0x18) == tpl + 0x20 && rq(tpl + 0x190) == tpl + 0x198
            && rq(tpl + 0x268) == tpl + 0x270 && rq(tpl + ST_ASSET) != 0,
        None => false,
    }
}

/// The wheel's UI table is there, with the template's row (install_row copies its last two fields).
pub unsafe fn ui_ready(r: usize) -> bool {
    let tab = rq(r + O_TAB); let n = (rd(r + O_TAB_CNT) & 0xffff) as usize;
    tab != 0 && (0..n).any(|i| rd(tab + i * ROW_SIZE) == TEMPLATE)
}

/// Prepare private records. Do not expose the station until its text and mixer are ready.
pub unsafe fn prepare_station(r: usize) -> Result<usize, String> {
    if let Some((_, t)) = find_in_list(r, TEMPLATE) { TEMPLATE_AT.store(t, Ordering::SeqCst); }
    if find_in_list(r, RC_HASH).is_some() { return Err("another NetEase station is already present".into()); }
    let (ti, tpl) = find_in_list(r, TEMPLATE).ok_or("template station (VCRR) not in the list")?;
    let ok = rq(tpl) == tpl && rq(tpl + 0x18) == tpl + 0x20 && rq(tpl + 0x190) == tpl + 0x198 && rq(tpl + 0x268) == tpl + 0x270;
    if !ok { return Err("template self pointers do not match the known layout".into()); }
    let count = station_count(r) as usize; let wheel = wheel_count(r) as usize;
    if !(100..255).contains(&count) || !(20..=24).contains(&wheel) { return Err(format!("unexpected count {count} / wheel {wheel}")); }
    let asset = rq(tpl + ST_ASSET);
    let page = VirtualAlloc(std::ptr::null(), 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE) as usize;
    if page == 0 { return Err("VirtualAlloc failed".into()); }
    let st = std::slice::from_raw_parts_mut(page as *mut u8, ST_SIZE);
    st.copy_from_slice(std::slice::from_raw_parts(tpl as *const u8, ST_SIZE));
    let a = std::slice::from_raw_parts_mut((page + AS_OFF) as *mut u8, AS_MAX);
    a.copy_from_slice(std::slice::from_raw_parts(asset as *const u8, AS_MAX));
    let mut alen = AS_MAX;
    for k in 12..AS_MAX - 5 { if a[k] == 0x10 && a[k + 2] == 0xa0 && a[k + 3] == 0xaa && a[k + 4] == 0xaa { alen = k; break; } }
    for x in &mut a[alen..] { *x = 0; }
    // self pointers, asset pointer
    for (off, d) in [(0usize, 0usize), (0x18, 0x20), (0x190, 0x198), (0x268, 0x270)] { wq(page + off, page + d); }
    wq(page + ST_ASSET, page + AS_OFF);
    // The clone inherits VCRR's audio id. Leave it unassigned so the game gives our station a distinct id when first
    // selected; otherwise inject.rs's sound-id match replaces VCRR's own wave players too.
    core::ptr::write_unaligned((page + crate::inject::ST_SOUND_ID) as *mut u16, u16::MAX);
    // add3 resets: empty stream list, PS5 T3 resets shifted -8 from +0x330, no physical slot
    wd(page + 0x14, 0); st[0x20..0x120].fill(0);
    wq(page + 0x330, 0xffffffff); wd(page + 0x338, 0); wq(page + 0x340, 0x7f); wq(page + 0x348, 0x7f);
    st[0x350..0x360].fill(0); st[0x368..0x3a0].fill(0); wq(page + 0x3a0, 0xbff0000000000000);
    st[0x3e7..0x60a].fill(0); wd(page + ST_SLOT, 0xffffffff);
    // asset: our hash, no tracks, no refs
    wd(page + AS_OFF + 8, RC_HASH);
    if alen > 0x48 { wd(page + AS_OFF + 0x3c, 0); a[0x40..alen].fill(0); }
    wd(page + AS_OFF + 0x38, 0); wd(page + AS_OFF + 0x14, 0xffffffff); a[0x18..0x40].fill(0);
    wd(page + AS_OFF + 0x2c, 0xffffffff); // no stereo submix effect (0 is not "none"; matters once the station plays, item 3)
    log(&format!("clone page {page:#x} from template wheel[{ti}] {tpl:#x} (asset {alen:#x} bytes)"));
    CLONE.store(page, Ordering::SeqCst);
    Ok(page)
}

pub unsafe fn publish_station(r: usize, page: usize) -> Result<usize, String> {
    let count = station_count(r) as usize; let wheel = wheel_count(r) as usize;
    if page == 0 || page != CLONE.load(Ordering::Acquire) || !(100..255).contains(&count)
        || !(20..=24).contains(&wheel) || find_in_list(r, RC_HASH).is_some() {
        return Err("station registry changed before publication".into());
    }
    let l = r + O_LIST;
    wq(l + 8 * count, rq(l + 8 * wheel)); wd(r + O_COUNT, (count + 1) as u32);
    wq(l + 8 * wheel, page); wd(r + O_WHEEL, (wheel + 1) as u32); wd(r + O_CHANGE, 1);
    log(&format!("custom station inserted at wheel slot {wheel}; count {count}->{}", count + 1));
    Ok(page)
}

#[inline] unsafe fn copy_row(e: usize, out: usize) { wd(out, rd(e)); wd(out + 4, rd(e + 4)); wq(out + 8, rq(e + 8)); wd(out + 0x10, rd(e + 0x10)); }

/// The game's row scan, as the game does it, with our row after the game's rows. Runs on the game's script thread,
/// under its native's lock: no locks, no allocation, no logging here.
unsafe extern "system" fn row_scan(rows: usize, count: u16, hash: u32, out: usize) {
    let mut e = rows;
    for _ in 0..count {
        if rd(e) == hash { copy_row(e, out); return; }
        e += ROW_SIZE;
    }
    let ours = ROW.load(Ordering::Acquire);
    if hash == RC_HASH && ours != 0 {
        #[cfg(feature = "dev")] ROW_ASKS.fetch_add(1, Ordering::Relaxed);
        copy_row(ours, out); return;
    }
    wd(out + 4, NO_TEXT);
}

/// Research builds: how often the wheel asked for our row (logged by dev_tick when it changes).
#[cfg(feature = "dev")] static ROW_ASKS: std::sync::atomic::AtomicU32 = std::sync::atomic::AtomicU32::new(0);
#[cfg(feature = "dev")] static ROW_ASKS_LOGGED: std::sync::atomic::AtomicU32 = std::sync::atomic::AtomicU32::new(0);
#[cfg(feature = "dev")]
pub fn dev_tick() {
    let n = ROW_ASKS.load(Ordering::Relaxed);
    if n != ROW_ASKS_LOGGED.swap(n, Ordering::Relaxed) { log(&format!("UI row: the wheel asked for our row {n} times so far")); }
}

/// Our row is answered (install_row has run).
pub fn row_in() -> bool { ROW_IN.load(Ordering::SeqCst) }

/// Our wheel row: {RC_HASH, NAME_KEY, icon::OWN_KEY, the template row's last two fields}, answered by our scan.
/// Ok(true): in. Err: not yet (lib.rs retries). Ok(false): never (logged).
pub unsafe fn install_row(image: usize, r: usize) -> Result<bool, String> {
    if row_in() { return Ok(true); }
    let tab = rq(r + O_TAB); let n = (rd(r + O_TAB_CNT) & 0xffff) as usize;
    if tab == 0 || n == 0 { return Err("the wheel's UI table is not there".into()); }
    let rows = || (0..n).map(|i| tab + i * ROW_SIZE);
    // a build before 0.3.3 gave our hash to a game row (Thrillbilly's) in this process: its own values are gone
    if let Some(e) = rows().find(|&e| rd(e) == RC_HASH) {
        log(&format!("UI row: the game's table already has a row with our hash ({e:#x}, text key {:#x}): an older build changed it in this game session; restart the game", rd(e + 4)));
        return Ok(false);
    }
    let tpl = rows().find(|&e| rd(e) == TEMPLATE).ok_or("the template's row (VCRR) is not in the UI table")?;
    let mut row = ROW.load(Ordering::SeqCst);
    if row == 0 {
        row = VirtualAlloc(std::ptr::null(), 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE) as usize;
        if row == 0 { log("UI row: VirtualAlloc failed"); return Ok(false); }
        wd(row, RC_HASH); wd(row + 4, NAME_KEY); wq(row + 8, crate::icon::OWN_KEY as usize);
        wd(row + 0x10, rd(tpl + 0x10)); wd(row + 0x14, rd(tpl + 0x14));
        // complete before the scan can hand it out
        ROW.store(row, Ordering::Release);
    }
    // our name's text block: the template's name's (songs.rs resolve_hook)
    crate::songs::MODEL_NAME_KEY.store(rd(tpl + 4), Ordering::SeqCst);
    let Some(mut at) = hook::near_page(image) else { log("UI row: no free page near the image"); return Ok(false) };
    if let Err(e) = hook::replace(&mut at, image + FN_ROW_SCAN, ROW_SCAN_LEN, &ROW_SCAN_SHA256, row_scan as *const () as usize, &PATCHES) {
        log(&format!("UI row: {e}; no row of ours (no station name or icon on the wheel)"));
        return Ok(false);
    }
    ROW_IN.store(true, Ordering::SeqCst);
    set_changed(r);
    log(&format!("UI row: ours at {row:#x} (hash {RC_HASH:#x}, text key {NAME_KEY:#x}, icon key {:#x}, last fields {:#x} {:#x} as VCRR's) through the row scan; the game's {n} rows untouched; name block from VCRR's name key {:#x}",
        crate::icon::OWN_KEY, rd(row + 0x10), rd(row + 0x14), rd(tpl + 4)));
    Ok(true)
}

/// The game's scan back (live unloads only: see DllMain). The clone then has no row: no name, no icon.
pub unsafe fn teardown_row() {
    if !row_in() { return; }
    let n = hook::undo_detours(&PATCHES);
    ROW_IN.store(false, Ordering::SeqCst);
    log(&format!("UI row: the game's scan back ({n} patch)"));
}

/// Our station's name into the clone page's label buffer (songs.rs's name object points at it; tools/radio_link.py
/// writes it too).
pub unsafe fn write_name(buf: usize, text: &str) {
    let b = text.as_bytes(); let n = b.len().min(NAME_MAX - 1);
    std::ptr::copy_nonoverlapping(b.as_ptr(), buf as *mut u8, n); std::ptr::write_bytes((buf + n) as *mut u8, 0, NAME_MAX - n);
}

// Run the real station insertion on an isolated synthetic registry. No game data or game thread.
#[cfg(feature = "offline")]
pub unsafe fn test_registry() -> bool {
    let mut registry = vec![0u64; 1024];
    let r = registry.as_mut_ptr() as usize;
    let mut entries = vec![[0u64; ST_SIZE / 8]; 141];
    let mut assets = vec![[0u64; AS_MAX / 8]; 141];
    wd(r + O_COUNT, 141); wd(r + O_WHEEL, 22);
    for (i,item) in entries.iter_mut().enumerate() {
        let addr = item.as_mut_ptr() as usize;
        let asset = assets[i].as_mut_ptr() as usize;
        wq(r + O_LIST + i*8, addr);
        wq(addr + ST_ASSET, asset);
        wd(asset+8, if i == 4 { TEMPLATE } else { (i+1) as u32 });
        for (off,delta) in [(0,0), (0x18,0x20), (0x190,0x198), (0x268,0x270)] { wq(addr+off,addr+delta); }
    }
    let saved = entries.clone(); let saved_assets = assets.clone();
    let old: Vec<_> = (0..141).map(|i| station_at(r,i)).collect();
    if !template_ready(r) { return false; }
    let Ok(new) = prepare_station(r) else { return false; };
    if station_count(r) != 141 || wheel_count(r) != 22 || publish_station(r,new).is_err() { return false; }
    let unique = station_hash(new) == RC_HASH && station_count(r) == 142 && wheel_count(r) == 23
        && station_at(r,22) == new && publish_station(r,new).is_err() && wheel_count(r) == 23;
    let preserved = (0..141).all(|i| old[i] == station_at(r,if i == 22 {141} else {i}));
    let unchanged = entries == saved && assets == saved_assets;
    let filtered = crate::automatic::check(new, old[4]);
    CLONE.store(0,Ordering::Release); TEMPLATE_AT.store(0,Ordering::Release);
    windows_sys::Win32::System::Memory::VirtualFree(new as *mut _,0,windows_sys::Win32::System::Memory::MEM_RELEASE);
    unique && preserved && unchanged && filtered
}
