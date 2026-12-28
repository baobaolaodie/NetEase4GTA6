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
    fn ner_vehicle(car: i32, tuned: i32, frozen: i32, continuing: i32);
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
    let valid = !s.tick(1,true,false) && s.tick(1,true,false) && !s.tick(2,true,false)
        && s.tick(2,true,false) && !s.tick(2,false,false) && !s.tick(0,false,false)
        && !s.tick(3,true,true) && !s.tick(3,true,false) && s.tick(3,true,false);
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
struct Reception { prior: usize, confirmed: bool }
impl Reception {
    fn tick(&mut self, car: usize, tuned: bool, frozen: bool) -> bool {
        if frozen { return false; }
        let candidate = if tuned {car} else {0};
        self.confirmed = candidate != 0 && candidate == self.prior;
        self.prior = candidate;
        self.confirmed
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
    let mut hits = 0;
    let mut last_sound = None::<Instant>;
    let mut last_active = false;
    let mut seen_block = false;
    let mut round = 0u64;
    while !crate::QUIT.load(Ordering::Relaxed) {
        let mut phase = clock.phase();
        // The radio and its vehicle may be torn down during a reload. Never query them then.
        let r = if phase == Phase::Running { game::radio_object(base) } else { 0 };
        if phase == Phase::Running && r == 0 { phase = Phase::Unavailable; }
        if last_phase != Some(phase) {
            if phase != Phase::Running {
                ner_vehicle(0, 0, 1, 0);
                if phase != Phase::Paused { state = Reception::default(); last_sound = None; }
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
        let car = game::rq(r + game::O_PLAYER_VEH);
        let tuned = car != 0 && game::radio_on(r) && game::player_station(base,r) == station;
        let active = state.tick(car, tuned, false);
        let now_hits = inject::HITS.load(Ordering::Relaxed);
        if hits != now_hits { hits = now_hits; last_sound = Some(Instant::now()); }
        let tail = last_sound.is_some_and(|t| t.elapsed() < Duration::from_millis(400));
        ner_vehicle((car != 0) as i32, active as i32, 0, tail as i32);
        if active != last_active {
            last_active = active;
            log(if active { "tuned to NetEase" } else { "left NetEase or frozen" });
        }
        if round%4 == 0 && (active || tail || !previous.0.is_empty() || !previous.1.is_empty()) {
            let mut title = [0u8;512]; let mut artist = [0u8;512];
            let track = if ner_track(title.as_mut_ptr().cast(),512,artist.as_mut_ptr().cast(),512) != 0 {
                (clean(&title),clean(&artist))
            } else { (String::new(),String::new()) };
            if track != previous { songs::set_song(&track.0,&track.1); previous = track; }
            if !seen_block && inject::BLOCKS.load(Ordering::Relaxed) > 0 {
                log("first decoded PCM block consumed by game mixer"); seen_block = true;
            }
        }
        round = round.wrapping_add(1);
        std::thread::sleep(Duration::from_millis(50));
    }
    SOURCE.store(false,Ordering::Release);
    Ok(())
}
