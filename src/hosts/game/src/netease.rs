// Adapted from c4k3ss/GTA-VI-Spotify-Radio v0.3.5 (MIT); see ../LICENSE.
//! Only this module talks to the C++ engine. No desktop capture, mute hacks, or second queue.
use std::{ffi::{CStr, CString}, sync::atomic::{AtomicBool, Ordering}, time::{Duration, Instant}};
use crate::{game, icon, inject, log, songs};
use crate::session_clock::{SessionClock, Phase};
#[cfg(feature = "offline")]
use crate::setup;

extern "C" {
    fn ner_start(dir: *const i8) -> i32;
    fn ner_read(dst: *mut f32, frames: u32) -> u32;
    fn ner_track(title: *mut i8, cap: u32, artist: *mut i8, cap_artist: u32) -> i32;
    fn ner_reception(requested: i32, frozen: i32);
    fn ner_station_language() -> i32;
}

static SOURCE: AtomicBool = AtomicBool::new(false);

#[cfg(feature = "offline")]
#[no_mangle]
pub unsafe extern "C" fn test_mix_block(out: *mut [f32; inject::FRAMES * 3]) {
    SOURCE.store(true, Ordering::Release);
    inject::build(&mut *out);
}

#[cfg(feature = "offline")]
#[no_mangle]
pub extern "C" fn test_station_policy() -> i32 {
    let mut s = Reception::default();
    // A tunes in. After exit and a switch to another station in B, A still requests audio.
    let first = !s.sample(0, 1) && s.delay_ms() == 50 && !s.sample(1, 2) && s.delay_ms() == 10
        && !s.sample(2, 3) && s.sample(2, 4) && s.delay_ms() == 50;
    let on_foot = s.sample(0, 5);
    let in_b = s.sample(0, 6) && s.sample(0, 7);
    let valid = first && on_foot && in_b && !s.sample(0, 7) && s.sample(0, 8);
    let preserved = unsafe { setup::test_registry() };
    (crate::session_clock::check() && preserved && valid && songs::joaat("netease_radio") == setup::RC_HASH
        && songs::joaat("netease_station_name") == setup::NAME_KEY
        && clean("静音~n~测试\n\0".as_bytes()) == "静音 n 测试") as i32
}

pub unsafe fn read(stereo: &mut [f32; inject::FRAMES * 2]) -> u32 {
    if !SOURCE.load(Ordering::Acquire) { return 0; }
    ner_read(stereo.as_mut_ptr(), inject::FRAMES as u32)
}

pub fn station_name() -> &'static str {
    match unsafe { ner_station_language() } {
        1 => "网易云音乐", 2 => "網易雲音樂", 3 => "NetEase Cloud Music",
        _ => match unsafe { windows_sys::Win32::Globalization::GetUserDefaultUILanguage() } {
            0x0404 | 0x0c04 | 0x1404 => "網易雲音樂",
            0x0804 | 0x1004 => "网易云音乐",
            _ => "NetEase Cloud Music",
        },
    }
}

fn clean(bytes: &[u8]) -> String {
    let raw = CStr::from_bytes_until_nul(bytes).unwrap_or_default().to_string_lossy();
    raw.split(|c: char| c.is_control() || matches!(c, '~' | '<' | '>')).filter(|s| !s.is_empty()).collect::<Vec<_>>().join(" ")
}

#[derive(Default)]
struct Reception { prior: usize, selected_once: bool, hits: u64 }

impl Reception {
    // Only shorten the confirmation interval for a prospective first tune.
    fn delay_ms(&self) -> u64 {
        if !self.selected_once && self.prior != 0 { 10 } else { 50 }
    }

    // Before first selection, background radios must not initiate a download.
    // Afterwards only the game knows which receivers still need this station.
    fn sample(&mut self, selected_car: usize, hits: u64) -> bool {
        let requested = hits != self.hits;
        self.hits = hits;
        if !self.selected_once {
            self.selected_once = selected_car != 0 && selected_car == self.prior;
            self.prior = selected_car;
        }
        self.selected_once && requested
    }
}

pub unsafe fn start_source() -> Result<(), String> {
    let dir = crate::our_dir().join("NetEaseRadio");
    let path = CString::new(dir.to_string_lossy().as_bytes()).map_err(|_| "invalid path")?;
    if ner_start(path.as_ptr()) == 0 {
        return Err("cannot open profile; close NetEaseRadioWeb before starting the game".into());
    }
    SOURCE.store(true, Ordering::Release);
    Ok(())
}

pub unsafe fn run(base: usize, station: usize, mut icon_status: u32, clock: SessionClock) -> Result<(), String> {
    let mut last_phase = None;
    let mut state = Reception::default();
    let mut previous = (String::new(),String::new());
    let mut last_active = None;
    let mut seen_block = false;
    let mut first_request = None;
    let mut round = 0u64;
    while !crate::QUIT.load(Ordering::Relaxed) {
        let mut phase = clock.phase();
        // The radio and its vehicle may be torn down during a reload. Never query them then.
        let r = if phase == Phase::Running { game::radio_object(base) } else { 0 };
        if phase == Phase::Running && r == 0 { phase = Phase::Unavailable; }
        if last_phase != Some(phase) {
            if phase != Phase::Running {
                ner_reception(0, 1);
                last_active = None;
                state.prior = 0;
            } else {
                // Discard requests that arrived while paused or loading.
                state.hits = inject::HITS.load(Ordering::Relaxed);
            }
            log(&format!("radio clock: {phase:?}"));
            last_phase = Some(phase);
        }
        if phase != Phase::Running {
            std::thread::sleep(Duration::from_millis(50));
            continue;
        }
        if round%20 == 0 && round < 2400 && matches!(icon_status,1|2|8) {
            icon_status = icon::vi_icon_install(std::ptr::null());
        }
        // The embedded tile is static. Keep initial publication responsive; after that
        // only check that its slot is still valid once a second.
        if icon_status == 0 && round % (if round < 200 { 2 } else { 20 }) == 0 { icon::keep(base); }
        let selected_car = if !state.selected_once && game::radio_on(r) && game::player_station(base, r) == station {
            game::rq(r + game::O_PLAYER_VEH)
        } else { 0 };
        let was_selected = state.selected_once;
        let active = state.sample(selected_car, inject::HITS.load(Ordering::Relaxed));
        if last_active != Some(active) {
            if active && !seen_block { first_request = Some(Instant::now()); }
            ner_reception(active as i32, 0);
            last_active = Some(active);
            log(if active { "mixer requesting NetEase" } else { "mixer idle for NetEase" });
        }
        if !was_selected && state.selected_once { log("first player station selection observed"); }
        if round % 100 == 0 { crate::automatic::report(); }
        if !seen_block && inject::BLOCKS.load(Ordering::Relaxed) > 0 {
            if let Some(started) = first_request {
                log(&format!("first decoded PCM block observed after {} ms from latest request", started.elapsed().as_millis()));
                seen_block = true;
            }
        }
        if round%4 == 0 && (active || !previous.0.is_empty() || !previous.1.is_empty()) {
            let mut title = [0u8;512]; let mut artist = [0u8;512];
            let track = if ner_track(title.as_mut_ptr().cast(),512,artist.as_mut_ptr().cast(),512) != 0 {
                (clean(&title),clean(&artist))
            } else { (String::new(),String::new()) };
            if track != previous { songs::set_song(&track.0,&track.1); previous = track; }
        }
        round = round.wrapping_add(1);
        std::thread::sleep(Duration::from_millis(state.delay_ms()));
    }
    SOURCE.store(false,Ordering::Release);
    Ok(())
}
