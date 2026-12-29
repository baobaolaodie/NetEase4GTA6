// Adapted from c4k3ss/GTA-VI-Spotify-Radio v0.3.5 (MIT); see ../LICENSE.
#![allow(dead_code)]
use std::io::Write as _;
use std::sync::atomic::{AtomicBool, Ordering};
use windows_sys::Win32::Foundation::{CloseHandle, FreeLibrary, GetLastError, ERROR_ALREADY_EXISTS, HANDLE, HMODULE};
use windows_sys::Win32::System::LibraryLoader::{GetModuleFileNameW, GetModuleHandleExW, GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS};
use windows_sys::Win32::System::ProcessStatus::{EnumProcessModules, GetModuleFileNameExW, GetModuleInformation, MODULEINFO};
use windows_sys::Win32::System::Threading::{CreateMutexW, GetCurrentProcess};
#[cfg(not(feature = "offline"))]
use windows_sys::Win32::{Foundation::{BOOL,HINSTANCE,TRUE},System::{SystemServices::{DLL_PROCESS_ATTACH,DLL_PROCESS_DETACH},Threading::CreateThread}};

mod game;
mod session_clock;
mod automatic;
mod hook;
mod setup;
pub mod probe;
pub mod icon;
mod songs;
mod silence;
mod inject;
mod netease;
/// Only the supported 1.0.2.1 image may start this station.
const GAME_TIMESTAMP: u32 = 0x6af7_83d4;
/// The game image was found by its code (signature()): exports that touch game memory refuse to run before that.
static BUILD_OK: AtomicBool = AtomicBool::new(false);
pub fn build_ok() -> bool { BUILD_OK.load(Ordering::SeqCst) }

/// Process exit signal. This module is not hot reloadable.
pub(crate) static QUIT: AtomicBool = AtomicBool::new(false);

/// Sleep `secs` in 100 ms steps; false = unload requested.
fn nap(secs: u64) -> bool {
    for _ in 0..secs * 10 { if QUIT.load(Ordering::SeqCst) { return false; } std::thread::sleep(std::time::Duration::from_millis(100)); }
    !QUIT.load(Ordering::SeqCst)
}
static IMAGE: std::sync::atomic::AtomicUsize = std::sync::atomic::AtomicUsize::new(0);
static mut OUR_MODULE: HMODULE = std::ptr::null_mut();
// One station owner per game process.
static mut INSTANCE: HANDLE = std::ptr::null_mut();

pub fn log(msg: &str) {
    let path = our_dir().join("NetEaseRadio-native.log");
    if let Ok(mut f) = std::fs::OpenOptions::new().create(true).append(true).open(path) {
        let t = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0);
        // one write per line: two threads' lines do not mix (writeln! writes in pieces; the file is opened to append)
        let _ = f.write_all(format!("{:>6} {}\n", t % 100000, msg).as_bytes());
    }
}

pub fn our_dir() -> std::path::PathBuf {
    let p = our_path();
    p.parent().map(|d| d.to_path_buf()).unwrap_or_else(|| std::path::PathBuf::from("."))
}

/// A path as the log shows it, without the player's Windows user name (logs get pasted into public issues): the profile
/// folder reads %USERPROFILE%, and the name reads <user> wherever else it shows (C:\Users\<name>, Wine's \home\<name>,
/// or any folder named like the profile).
pub fn log_path(p: &std::path::Path) -> String {
    let user = std::env::var("USERNAME").ok();
    hide_user(p, std::env::var_os("USERPROFILE").map(std::path::PathBuf::from).as_deref(), user.as_deref())
}

fn hide_user(p: &std::path::Path, home: Option<&std::path::Path>, user: Option<&str>) -> String {
    use std::path::{Component, Prefix};
    // \\?\C: is C: and \\?\UNC\server\share is \\server\share: the same folder either way
    let key = |c: &Component| match c {
        Component::Prefix(x) => match x.kind() {
            Prefix::VerbatimDisk(d) | Prefix::Disk(d) => format!("{}:", (d as char).to_ascii_lowercase()),
            Prefix::VerbatimUNC(s, h) | Prefix::UNC(s, h) => format!(r"\\{}\{}", s.to_string_lossy(), h.to_string_lossy()).to_lowercase(),
            _ => c.as_os_str().to_string_lossy().to_lowercase(),
        },
        _ => c.as_os_str().to_string_lossy().to_lowercase(),
    };
    let parts: Vec<Component> = p.components().collect();
    let hs: Vec<Component> = home.map(|h| h.components().collect()).unwrap_or_default();
    // the profile's own folder name; a home of only a drive (or nothing) would match every path on it
    let name = match hs.last() { Some(c @ Component::Normal(_)) => Some(key(c)), _ => None };
    // the profile folder's name and the account name: they differ after a rename, or as C:\Users\Bob.PC
    let names: Vec<String> = name.iter().cloned().chain(user.map(str::to_lowercase)).filter(|n| !n.is_empty()).collect();
    let named = |n: &str| names.iter().any(|x| x == n);
    let inside = name.is_some() && parts.len() >= hs.len() && parts.iter().zip(&hs).all(|(a, b)| key(a) == key(b));
    let (mut out, skip) = if inside { (std::path::PathBuf::from("%USERPROFILE%"), hs.len()) } else { (std::path::PathBuf::new(), 0) };
    let (mut normal, mut users) = (0, false);
    for c in &parts[skip..] {
        if let Component::Prefix(x) = c {
            if let Prefix::UNC(s, h) | Prefix::VerbatimUNC(s, h) = x.kind() {
                // a server or share named like the user: \\server\Bob
                let hide = |n: &std::ffi::OsStr| {
                    let n = n.to_string_lossy();
                    if named(&n.to_lowercase()) { "<user>".to_string() } else { n.into_owned() }
                };
                out.push(format!(r"\\{}\{}", hide(s), hide(h)));
                continue;
            }
        }
        if let Component::Normal(_) = c {
            normal += 1;
            let k = key(c);
            if (normal == 2 && users) || named(&k) { out.push("<user>"); continue; }
            if normal == 1 && !inside { users = k == "users" || k == "home"; }
        }
        out.push(c.as_os_str());
    }
    out.display().to_string()
}

/// Full path of this DLL.
pub fn our_path() -> std::path::PathBuf {
    let mut buf = [0u16; 1024];
    let n = unsafe { GetModuleFileNameW(OUR_MODULE, buf.as_mut_ptr(), buf.len() as u32) } as usize;
    std::path::PathBuf::from(String::from_utf16_lossy(&buf[..n]))
}

/// Code bytes of build 1.0.2.1 where this DLL hooks it (function entries and call instructions): (hits, sites) in the
/// module at `base`. Runtimes patch other places in the image (larp: tex_lock and 13 loads); an earlier copy of this
/// DLL leaves its music guard in, and another mod may hook a few of these, so most of them is enough (is_game).
unsafe fn signature(base: usize, size: usize) -> (usize, usize) {
    let sites: Vec<(usize, Vec<u8>)> = vec![
        (silence::FN_CREATE_STREAM, silence::PROLOGUE.to_vec()),
        (songs::FN_TEXT_RESOLVE, songs::PRO_RESOLVE.to_vec()),
        (songs::FN_TITLE_KEY, songs::PRO_KEY.to_vec()),
        (songs::FN_ARTIST_KEY, songs::PRO_KEY.to_vec()),
        (songs::FN_TITLE_STREAM_KEY, songs::PRO_STREAM_KEY.to_vec()),
        (songs::FN_ARTIST_STREAM_KEY, songs::PRO_STREAM_KEY.to_vec()),
    ];
    let hits = sites.iter().filter(|(rva, want)| {
        rva + want.len() <= size && probe::readable(base + rva, want.len())
            && std::slice::from_raw_parts((base + rva) as *const u8, want.len()) == want.as_slice()
    }).count();
    (hits, sites.len())
}
fn is_game((hits, sites): (usize, usize)) -> bool { hits * 4 >= sites * 3 }

/// The module list: the game image (found by its code), or else whether a module of 16 MB or more named like a
/// runtime's game image (`*-image-*`) is there with other code (another game build, or not filled in yet).
enum Scan { Game { base: usize, size: usize, name: String, sig: (usize, usize) }, Other { name: String, sig: (usize, usize) }, Nothing }

unsafe fn scan_modules() -> Scan {
    let proc = GetCurrentProcess();
    let mut mods = [std::ptr::null_mut::<core::ffi::c_void>(); 1024];
    let mut needed = 0u32;
    if EnumProcessModules(proc, mods.as_mut_ptr() as *mut HMODULE, (mods.len() * 8) as u32, &mut needed) == 0 { return Scan::Nothing; }
    let n = (needed as usize / 8).min(mods.len());
    let mut other = Scan::Nothing;
    for &m in &mods[..n] {
        // a reference of our own while it is looked at: the module cannot be unloaded under the reads (gone: skipped)
        let mut held: HMODULE = std::ptr::null_mut();
        if GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, m as *const u16, &mut held) == 0 || held != m as HMODULE {
            if !held.is_null() { FreeLibrary(held); }
            continue;
        }
        let r = look_at(proc, held);
        FreeLibrary(held);
        match r {
            Some(Scan::Game { base, size, name, sig }) => return Scan::Game { base, size, name, sig },
            Some(o) => other = o,
            None => {}
        }
    }
    other
}

/// One module, held by the caller: the game, a runtime image module with other code, or None.
unsafe fn look_at(proc: HANDLE, m: HMODULE) -> Option<Scan> {
    let mut info = MODULEINFO { lpBaseOfDll: std::ptr::null_mut(), SizeOfImage: 0, EntryPoint: std::ptr::null_mut() };
    if GetModuleInformation(proc, m, &mut info, std::mem::size_of::<MODULEINFO>() as u32) == 0 { return None; }
    let (base, size) = (info.lpBaseOfDll as usize, info.SizeOfImage as usize);
    if size < 0x100_0000 { return None; } // the game is ~185 MB; a runtime's small Xbox system DLLs are under 1 MB
    let mut buf = [0u16; 512];
    let len = GetModuleFileNameExW(proc, m, buf.as_mut_ptr(), buf.len() as u32) as usize;
    let path = String::from_utf16_lossy(&buf[..len]);
    let name = path.rsplit(['\\', '/']).next().unwrap_or(&path).to_string();
    let sig = signature(base, size);
    if is_game(sig) { return Some(Scan::Game { base, size, name, sig }); }
    if name.to_lowercase().contains("-image-") { Some(Scan::Other { name, sig }) } else { None }
}

static FOUND: std::sync::Mutex<Option<(usize, usize)>> = std::sync::Mutex::new(None);

/// The game image (base, size), once found by its code; it stays mapped for the life of the process.
pub fn find_image() -> Option<(usize, usize)> {
    let found = FOUND.lock().ok().and_then(|f| *f);
    if found.is_some() { return found; }
    match unsafe { scan_modules() } {
        Scan::Game { base, size, .. } => { if let Ok(mut f) = FOUND.lock() { *f = Some((base, size)); } Some((base, size)) }
        _ => None,
    }
}

/// The image's PE header TimeDateStamp (0 if the header is not there).
unsafe fn pe_timestamp(base: usize) -> u32 {
    if !probe::readable(base, 0x40) || core::ptr::read_unaligned(base as *const u16) != 0x5a4d { return 0; }
    let e = core::ptr::read_unaligned((base + 0x3c) as *const u32) as usize;
    if e > 0x1000 || !probe::readable(base + e, 0x18) || core::ptr::read_unaligned((base + e) as *const u32) != 0x4550 { return 0; }
    core::ptr::read_unaligned((base + e + 8) as *const u32)
}

pub fn image_base() -> usize { IMAGE.load(Ordering::SeqCst) }
/// Wait (reads only) until the game has what the install steps use: the station list, the wheel's UI table and the
/// icon slot table. Loaded from Larp\mods\ the DLL starts with the process, long before
/// those exist; loaded into a running game they are all there at once. Returns the (current) radio object.
unsafe fn wait_ready(image: usize) -> Option<usize> {
    let t0 = std::time::Instant::now();
    let mut last = String::new();
    loop {
        let r = game::radio_object(image);
        let missing: Vec<&str> = if r == 0 { vec!["radio object"] } else {
            [("stations", setup::template_ready(r)), ("wheel UI table", setup::ui_ready(r)), ("icon slots", icon::ready(image))]
                .iter().filter(|p| !p.1).map(|p| p.0).collect()
        };
        if missing.is_empty() {
            let waited = t0.elapsed().as_secs();
            if waited >= 2 {
                log(&format!("radio ready after {waited} s"));
            }
            let r = game::radio_object(image);
            return if r != 0 { Some(r) } else { None };
        }
        let m = missing.join(", ");
        if m != last { log(&format!("ready: waiting for {m} ({} s)", t0.elapsed().as_secs())); last = m; }
        if !nap(2) { return None; }
    }
}

/// Run `f` until it succeeds, at most `tries` times `secs` apart; logs each new failure. None = gave up.
fn retry<T>(what: &str, tries: u32, secs: u64, mut f: impl FnMut() -> Result<T, String>) -> Option<T> {
    let mut last = String::new();
    for i in 0..tries {
        match f() {
            Ok(v) => { if i > 0 { log(&format!("{what}: ok on try {}", i + 1)); } return Some(v); }
            Err(e) => { if e != last { log(&format!("{what}: {e} (try {}/{tries})", i + 1)); last = e; } }
        }
        if i + 1 < tries && !nap(secs) { log(&format!("{what}: unload requested, stopping")); return None; }
    }
    log(&format!("{what}: gave up after {tries} tries"));
    None
}

unsafe extern "system" fn main_thread(_: *mut core::ffi::c_void) -> u32 {
    match std::panic::catch_unwind(|| start_up()) {
        Ok(Ok(())) => 0,
        Ok(Err(reason)) => { log(&format!("startup stopped: {reason}")); 1 }
        Err(_) => { log("station control thread stopped unexpectedly"); 1 }
    }
}

fn start_up() -> Result<(), String> { unsafe {
    let folder = our_dir();
    for incompatible in ["NetEaseStationProbe.asi", "NetEaseRadio.asi", "vi_radio.dll", "vi_radio.asi"] {
        if folder.join(incompatible).is_file() { return Err(format!("conflicting plugin: {incompatible}")); }
    }
    let key: Vec<u16> = format!("Local\\NetEaseRadio_{}", std::process::id()).encode_utf16().chain(Some(0)).collect();
    let handle = CreateMutexW(std::ptr::null(), 0, key.as_ptr());
    if handle.is_null() || GetLastError() == ERROR_ALREADY_EXISTS {
        if !handle.is_null() { CloseHandle(handle); }
        return Err("another copy is active".into());
    }
    INSTANCE = handle;
    log(&format!("NetEaseRadio native {}: waiting for supported game (1.0.2.1)", env!("CARGO_PKG_VERSION")));
    let mut found = None;
    for _ in 0..180 {
        if let Some((base, size)) = find_image() {
            if pe_timestamp(base) != GAME_TIMESTAMP { return Err("different game build".into()); }
            found = Some((base,size)); break;
        }
        if !nap(1) { return Ok(()); }
    }
    let (base, size) = found.ok_or("game not found")?;
    let clock = session_clock::SessionClock::bind(base,size).ok_or("game clock unavailable")?;
    BUILD_OK.store(true, Ordering::Release);
    let r = wait_ready(base).ok_or("radio unavailable")?;
    IMAGE.store(base, Ordering::Release);
    let before = game::wheel_count(r);
    let start = std::time::Instant::now();
    automatic::install(base, size)?;
    let filtered = start.elapsed();
    netease::start_source()?;
    let source = start.elapsed();
    let clone = setup::prepare_station(r)?;
    silence::install(base,clone)?;
    let label = clone + setup::NAME_OFF;
    setup::write_name(label, netease::station_name());
    songs::install(base, label)?;
    if !setup::install_row(base, r)? { return Err("cannot register independent wheel row".into()); }
    inject::install(base, clone)?;
    if game::radio_object(base) != r || game::wheel_count(r) != before {
        return Err("game radio changed during startup".into());
    }
    setup::publish_station(r,clone)?;
    let published = start.elapsed();
    let icon_status = icon::vi_icon_install(std::ptr::null());
    log(&format!("setup wall time: auto filters {filtered:?}, source {:?}, station {:?}, icon {:?}",
        source - filtered, published - source, start.elapsed() - published));
    log(&format!("native wheel {before} -> {}; icon status {icon_status}; mixer installed",game::wheel_count(r)));
    netease::run(base,clone,icon_status,clock)
} }

// The loader owns this DLL for the entire process. Never join workers from DllMain.
#[cfg(not(feature = "offline"))]
#[no_mangle]
pub unsafe extern "system" fn DllMain(module: HINSTANCE, reason: u32, _: *mut core::ffi::c_void) -> BOOL {
    if reason == DLL_PROCESS_ATTACH {
        OUR_MODULE = module;
        let thread = CreateThread(std::ptr::null(), 0, Some(main_thread), std::ptr::null(), 0, std::ptr::null_mut());
        if thread.is_null() { return 0; }
        CloseHandle(thread);
    } else if reason == DLL_PROCESS_DETACH {
        QUIT.store(true, Ordering::Release);
    }
    TRUE
}
