// Adapted from c4k3ss/GTA-VI-Spotify-Radio v0.3.5 (MIT); see ../LICENSE.
//! Only this module talks to the C++ engine. No desktop capture, mute hacks, or second queue.
use std::{ffi::{CStr, CString}, sync::atomic::{AtomicBool, Ordering}, time::{Duration, Instant}};
use windows_sys::Win32::UI::{Input::KeyboardAndMouse::GetAsyncKeyState, WindowsAndMessaging::{GetForegroundWindow,GetWindowThreadProcessId}};
use crate::{game, icon, inject, log, setup, songs};

extern "C" {
    fn ner_start(dir: *const i8) -> i32;
    fn ner_read(dst: *mut f32, frames: u32) -> u32;
    fn ner_track(title: *mut i8, cap: u32, artist: *mut i8, cap_artist: u32) -> i32;
    fn ner_vehicle(car: i32, tuned: i32, frozen: i32, continuing: i32);
    fn ner_command(code: i32);
    fn ner_ui_attach() -> i32;
    fn ner_ui_state() -> u32;
    fn ner_ui_language() -> i32;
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
    (preserved && valid && songs::joaat("netease_radio") == setup::RC_HASH
        && songs::joaat("netease_station_name") == setup::NAME_KEY
        && clean("静音~n~测试\n\0".as_bytes()) == "静音 n 测试") as i32
}

pub unsafe fn read(stereo: &mut [f32; inject::FRAMES * 2]) -> u32 {
    if !SOURCE.load(Ordering::Acquire) { return 0; }
    ner_read(stereo.as_mut_ptr(), inject::FRAMES as u32)
}

pub fn station_name() -> &'static str {
    match unsafe { ner_ui_language() } {
        9 => "網易雲音樂", 12 => "网易云音乐",
        -1 => match unsafe { windows_sys::Win32::Globalization::GetUserDefaultUILanguage() } {
            0x0404 | 0x0c04 | 0x1404 => "網易雲音樂",
            0x0804 | 0x1004 => "网易云音乐",
            _ => "NetEase Cloud Music",
        },
        _ => "NetEase Cloud Music",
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

unsafe fn media_keys(last: &mut u8, enabled: bool) {
    let mut pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &mut pid);
    if pid != std::process::id() || !enabled { *last = 0; return; }
    let mut keys = 0u8;
    if GetAsyncKeyState(0x12) < 0 {
        for (index,key) in [0x50,0x27,0x25].into_iter().enumerate() {
            if GetAsyncKeyState(key) < 0 { keys |= 1 << index; }
        }
    }
    let pressed = keys & !*last; *last = keys;
    if pressed != 0 { ner_command(pressed.trailing_zeros() as i32 + 1); }
}

pub unsafe fn start_source() -> Result<(), String> {
    let dir = crate::our_dir().join("NetEaseRadio");
    let path = CString::new(dir.to_string_lossy().as_bytes()).map_err(|_| "invalid path")?;
    let port = ner_start(path.as_ptr());
    if port == 0 { return Err("source or Web startup failed".into()); }
    SOURCE.store(true, Ordering::Release);
    log(&format!("PCM source ready; control http://127.0.0.1:{port}"));
    Ok(())
}

pub unsafe fn run(base: usize, station: usize, label: usize, mut icon_status: u32) -> Result<(), String> {
    let mut ui = false;
    let mut state = Reception::default();
    let (mut previous,mut keys) = ((String::new(),String::new()),0);
    let mut name = station_name();
    setup::write_name(label, name);
    let mut hits = 0;
    let mut last_sound = None::<Instant>;
    let mut last_active = false;
    let mut seen_block = false;
    let mut seen_ui = false;
    let mut round = 0u64;
    while !crate::QUIT.load(Ordering::Relaxed) {
        if round%20 == 0 && !ui && round < 2400 {
            ui = ner_ui_attach() != 0;
            if ui { log("ViceHook optional UI registered"); }
        }
        if round%20 == 0 {
            let language = ner_ui_language();
            if !seen_ui && language >= 0 { log(&format!("UI active, game language={language}")); seen_ui = true; }
            let desired = station_name();
            if name != desired { name = desired; setup::write_name(label, name); }
        }
        if round%20 == 0 && round < 2400 && matches!(icon_status,1|2|8) {
            icon_status = icon::vi_icon_install(std::ptr::null());
        }
        if icon_status == 0 && round%2 == 0 { icon::keep(base); }
        let r = game::radio_object(base);
        let frozen = r == 0 || (ner_ui_state() & 0x8000_0037) != 0;
        let car = if frozen { 0 } else { game::rq(r + game::O_PLAYER_VEH) };
        let tuned = car != 0 && game::radio_on(r) && game::player_station(base,r) == station;
        let active = state.tick(car, tuned, frozen);
        let now_hits = inject::HITS.load(Ordering::Relaxed);
        if hits != now_hits { hits = now_hits; last_sound = Some(Instant::now()); }
        let tail = last_sound.is_some_and(|t| t.elapsed() < Duration::from_millis(400));
        ner_vehicle((car != 0) as i32, active as i32, frozen as i32, tail as i32);
        if active != last_active {
            last_active = active;
            log(if active { "tuned to NetEase" } else { "left NetEase or frozen" });
        }
        media_keys(&mut keys, active);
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
