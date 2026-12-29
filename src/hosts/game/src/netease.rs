// Adapted from c4k3ss/GTA-VI-Spotify-Radio v0.3.5 (MIT); see the repository root LICENSE.
//! Only this module talks to the C++ engine. Audio is supplied through the game's own mixer.
use std::{ffi::{CStr, CString}, sync::atomic::{AtomicBool, Ordering}, time::{Duration, Instant}};
use crate::{game, icon, inject, log, songs};
use crate::session_clock::{SessionClock, Phase};
#[cfg(feature = "offline")]
use crate::setup;

extern "C" {
    fn ner_start(dir: *const i8) -> i32;
    fn ner_read(dst: *mut f32, frames: u32) -> u32;
    fn ner_track(title: *mut i8, cap: u32, artist: *mut i8, cap_artist: u32) -> i32;
    fn ner_reception(requested: i32, frozen: i32, idle_ms: u32);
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
    let first = !s.sample(0, 1, 50) && s.delay_ms() == 50
        && !s.sample(1, 2, 10) && s.delay_ms() == 10
        && !s.sample(2, 3, 10) && s.sample(2, 4, 50);
    let brief_gap = s.sample(0, 4, 50) && s.sample(0, 4, 50)
        && s.sample(0, 4, 50) && s.sample(0, 4, 50);
    let true_idle = !s.sample(0, 4, 50) && s.quiet_ms == 250;
    let resumed = s.sample(0, 5, 50) && s.take_resumed_gap_ms() == 250;
    // A remains selected when the player gets out and chooses another station in B.
    let on_foot_and_b = s.sample(0, 5, 50) && s.sample(0, 5, 50);
    s.freeze(5);
    let paused = !s.sample(0, 5, 50);
    let after_pause = s.sample(0, 6, 50);
    let valid = first && brief_gap && true_idle && resumed && on_foot_and_b && paused && after_pause;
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

const MIXER_GAP_GRACE_MS: u16 = 250; // tolerate short callback gaps before treating the station as idle

#[derive(Default)]
struct Reception {
    prior: usize,
    selected_once: bool,
    hits: u64,
    receiving: bool,
    quiet_ms: u16,
    resumed_gap_ms: u16,
}

impl Reception {
    // Only shorten the confirmation interval for a prospective first tune.
    fn delay_ms(&self) -> u64 {
        if !self.selected_once && self.prior != 0 { 10 } else { 50 }
    }

    // A 50 ms poll can land between mixer callbacks. Tolerate short gaps so a
    // transient miss cannot cancel an in-flight download or restart the decoder.
    fn sample(&mut self, selected_car: usize, hits: u64, elapsed_ms: u16) -> bool {
        let requested = hits != self.hits;
        self.hits = hits;
        if !self.selected_once {
            self.selected_once = selected_car != 0 && selected_car == self.prior;
            self.prior = selected_car;
        }
        if self.selected_once && requested {
            self.receiving = true;
            self.resumed_gap_ms = self.quiet_ms;
            self.quiet_ms = 0;
        } else if self.receiving {
            self.quiet_ms = self.quiet_ms.saturating_add(elapsed_ms).min(MIXER_GAP_GRACE_MS);
            if self.quiet_ms >= MIXER_GAP_GRACE_MS { self.receiving = false; }
        }
        self.selected_once && self.receiving
    }

    fn freeze(&mut self, hits: u64) {
        self.hits = hits;
        self.prior = 0;
        self.receiving = false;
        self.quiet_ms = 0;
        self.resumed_gap_ms = 0;
    }

    fn take_resumed_gap_ms(&mut self) -> u16 {
        std::mem::take(&mut self.resumed_gap_ms)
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
    let mut sampled_at = Instant::now();
    let session_start = Instant::now();
    while !crate::QUIT.load(Ordering::Relaxed) {
        let mut phase = clock.phase();
        // The radio and its vehicle may be torn down during a reload. Never query them then.
        let r = if phase == Phase::Running { game::radio_object(base) } else { 0 };
        if phase == Phase::Running && r == 0 { phase = Phase::Unavailable; }
        if last_phase != Some(phase) {
            if phase != Phase::Running {
                ner_reception(0, 1, 0);
                last_active = None;
                state.freeze(inject::HITS.load(Ordering::Relaxed));
            } else {
                // Discard requests that arrived while paused or loading.
                state.freeze(inject::HITS.load(Ordering::Relaxed));
            }
            log(&format!("radio clock: {phase:?} at +{} ms", session_start.elapsed().as_millis()));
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
        let elapsed_ms = sampled_at.elapsed().as_millis().min(u16::MAX as u128) as u16;
        sampled_at = Instant::now();
        let was_selected = state.selected_once;
        let active = state.sample(selected_car, inject::HITS.load(Ordering::Relaxed), elapsed_ms);
        if last_active != Some(active) {
            if active && !seen_block { first_request = Some(Instant::now()); }
            let idle_ms = if active { 0 } else { state.quiet_ms as u32 };
            ner_reception(active as i32, 0, idle_ms);
            last_active = Some(active);
            if active {
                let recovered = state.take_resumed_gap_ms();
                if recovered > 0 { log(&format!("mixer request resumed after {recovered} ms callback gap at +{} ms", session_start.elapsed().as_millis())); }
                log(&format!("mixer requesting NetEase at +{} ms", session_start.elapsed().as_millis()));
            } else {
                log(&format!("mixer idle after {} ms without callback at +{} ms", state.quiet_ms, session_start.elapsed().as_millis()));
            }
        }
        if !was_selected && state.selected_once { log(&format!("first player station selection observed at +{} ms", session_start.elapsed().as_millis())); }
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
