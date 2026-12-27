// Adapted from c4k3ss/GTA-VI-Spotify-Radio v0.3.5 (MIT); see ../LICENSE.
//! Code patching helpers: a trampoline page within +-2 GB of the game image (rel32 reach) and a guarded 5-byte call
//! rewrite with the original bytes verified first.
use windows_sys::Win32::System::Memory::{VirtualAlloc, VirtualProtect, VirtualQuery, MEMORY_BASIC_INFORMATION, MEM_COMMIT, MEM_FREE,
    MEM_RESERVE, PAGE_EXECUTE_READWRITE};
use windows_sys::Win32::System::Diagnostics::Debug::FlushInstructionCache;
use windows_sys::Win32::System::Threading::GetCurrentProcess;

/// One RWX page within rel32 reach of the whole image: the first free region after the image (same trick as
/// tools/silence.py), or, when there is none (a runtime that maps the image just under the top of the address space,
/// like Coroq, #47), the nearest free 64 KB block before it.
pub fn near_page(image: usize) -> Option<usize> {
    // Measured from the image start. The image is about 0xb10_0000 bytes, so a page up to REACH before it is still
    // within 2 GB of the image's last byte.
    const REACH: usize = 0x7000_0000;
    const GRAN: usize = 0x10000;
    let alloc = |at: usize| unsafe { VirtualAlloc(at as *const _, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE) } as usize;
    unsafe {
        let len = std::mem::size_of::<MEMORY_BASIC_INFORMATION>();
        let mut mbi: MEMORY_BASIC_INFORMATION = std::mem::zeroed();
        let mut a = image;
        while a < image + REACH {
            if VirtualQuery(a as *const _, &mut mbi, len) == 0 { break; } // past the top of the address space
            let b = mbi.BaseAddress as usize;
            if mbi.State == MEM_FREE && mbi.RegionSize >= 0x20000 {
                let want = (b + GRAN - 1) & !(GRAN - 1);
                if want < image + REACH { let p = alloc(want); if p != 0 { return Some(p); } }
            }
            a = b + mbi.RegionSize;
        }
        // Before the image, nearest first. A taken block is skipped whole: its allocation base is 64 KB aligned.
        // `want` never reaches 0, where VirtualAlloc would pick any address.
        let lo = image.saturating_sub(REACH);
        let mut want = (image & !(GRAN - 1)).checked_sub(GRAN)?;
        while want >= lo && want >= GRAN {
            if VirtualQuery(want as *const _, &mut mbi, len) == 0 { return None; }
            if mbi.State == MEM_FREE {
                let p = alloc(want);
                if p != 0 { return Some(p); }
                want -= GRAN;
            } else {
                want = ((mbi.AllocationBase as usize) & !(GRAN - 1)).min(want).checked_sub(GRAN)?;
            }
        }
        None
    }
}

pub fn rel32_call(site: usize, target: usize) -> [u8; 5] {
    let rel = (target as i64 - (site as i64 + 5)) as i32;
    let mut b = [0xe8u8; 5]; b[1..].copy_from_slice(&rel.to_le_bytes()); b
}

/// Replace 5 bytes at `site` if they equal `expect`. Returns Ok(()) or Err(current bytes).
pub fn patch5(site: usize, expect: [u8; 5], new: [u8; 5]) -> Result<(), [u8; 5]> {
    unsafe {
        let cur = *(site as *const [u8; 5]);
        if cur == new { return Ok(()); }
        if cur != expect { return Err(cur); }
        let mut old = 0u32;
        if VirtualProtect(site as *const _, 5, PAGE_EXECUTE_READWRITE, &mut old) == 0 { return Err(cur); }
        std::ptr::copy_nonoverlapping(new.as_ptr(), site as *mut u8, 5);
        let mut tmp = 0u32;
        VirtualProtect(site as *const _, 5, old, &mut tmp);
        FlushInstructionCache(GetCurrentProcess(), site as *const _, 5);
        Ok(())
    }
}

/// Replace `new.len()` bytes at `site` if they equal `expect` (same length). Ok(()) or Err(current bytes).
/// Bytes that fit in one aligned 8-byte word (function entries are 16-aligned) go in with one compare-exchange: the
/// write is never torn, and bytes next to it that change meanwhile (another mod's jump target) are kept. A thread
/// already part-way through the replaced instructions is not covered; patching a running function always had that risk.
pub fn patch_n(site: usize, expect: &[u8], new: &[u8]) -> Result<(), Vec<u8>> {
    use std::sync::atomic::{AtomicU64, Ordering::SeqCst};
    unsafe {
        let n = new.len();
        let cur = std::slice::from_raw_parts(site as *const u8, n).to_vec();
        if cur == new { return Ok(()); }
        if cur != expect { return Err(cur); }
        let mut old = 0u32;
        if VirtualProtect(site as *const _, n, PAGE_EXECUTE_READWRITE, &mut old) == 0 { return Err(cur); }
        let (word, at) = (site & !7, site & 7);
        let mut res = Ok(());
        if n > 0 && at + n <= 8 {
            let w = &*(word as *const AtomicU64);
            let mut was = w.load(SeqCst);
            loop {
                let mut b = was.to_le_bytes();
                if &b[at..at + n] != expect { res = Err(b[at..at + n].to_vec()); break; } // changed meanwhile
                b[at..at + n].copy_from_slice(new);
                match w.compare_exchange(was, u64::from_le_bytes(b), SeqCst, SeqCst) { Ok(_) => break, Err(now) => was = now }
            }
        } else {
            std::ptr::copy_nonoverlapping(new.as_ptr(), site as *mut u8, n);
        }
        let mut tmp = 0u32;
        VirtualProtect(site as *const _, n, old, &mut tmp);
        FlushInstructionCache(GetCurrentProcess(), site as *const _, n);
        res
    }
}

/// `jmp rel32` + nops to `len` bytes.
pub fn jmp_rel32(site: usize, target: usize, len: usize) -> Vec<u8> {
    let rel = (target as i64 - (site as i64 + 5)) as i32;
    let mut b = vec![0xe9u8]; b.extend_from_slice(&rel.to_le_bytes()); while b.len() < len { b.push(0x90); } b
}

/// A jump at a function entry, as hook libraries write them.
#[derive(Clone, Copy, PartialEq, Debug)]
enum Kind {
    /// `jmp rel32`
    Rel,
    /// `jmp [rip+disp32]`, reading its target from this slot (disp 0: the 8 bytes right after the instruction)
    Slot(usize),
    /// `mov rax/r11, imm64; jmp rax/r11`, this many bytes (position-independent)
    Reg(usize),
}

/// Where the jump at `at` goes, and its kind. None: no such jump. Not `jmp rel8`: that is a hot patch, whose hook goes
/// on 2 bytes into the function, into the bytes our 5-byte jump would take.
unsafe fn jump_at(at: usize) -> Option<(usize, Kind)> {
    if !crate::probe::readable(at, 14) { return None; }
    let b = std::slice::from_raw_parts(at as *const u8, 14);
    let i32_at = |i: usize| i32::from_le_bytes([b[i], b[i + 1], b[i + 2], b[i + 3]]) as isize;
    let u64_at = |i: usize| u64::from_le_bytes(b[i..i + 8].try_into().unwrap()) as usize;
    match b {
        [0xe9, ..] => Some((at.wrapping_add(5).wrapping_add_signed(i32_at(1)), Kind::Rel)),
        [0xff, 0x25, ..] => {
            let slot = at.wrapping_add(6).wrapping_add_signed(i32_at(2));
            if !crate::probe::readable(slot, 8) { return None; }
            Some((std::ptr::read_unaligned(slot as *const usize), Kind::Slot(slot)))
        }
        [0x48, 0xb8, _, _, _, _, _, _, _, _, 0xff, 0xe0, ..] => Some((u64_at(2), Kind::Reg(12))),
        [0x49, 0xbb, _, _, _, _, _, _, _, _, 0x41, 0xff, 0xe3, ..] => Some((u64_at(2), Kind::Reg(13))),
        _ => None,
    }
}

/// The loaded module a code address is in, as "name+0xoffset"; None if it is in none (a hook's code page, or freed).
pub fn owner(addr: usize) -> Option<String> {
    use windows_sys::Win32::System::LibraryLoader::{GetModuleFileNameW, GetModuleHandleExW,
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT};
    unsafe {
        let mut m = std::ptr::null_mut();
        if GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              addr as *const u16, &mut m) == 0 || m.is_null() { return None; }
        let mut buf = [0u16; 512];
        let n = GetModuleFileNameW(m, buf.as_mut_ptr(), buf.len() as u32) as usize;
        let path = String::from_utf16_lossy(&buf[..n]);
        let name = path.rsplit(['\\', '/']).next().filter(|s| !s.is_empty()).unwrap_or("?").to_string();
        Some(format!("{name}+{:#x}", addr - m as usize))
    }
}

/// Committed, executable memory at `a`.
unsafe fn executable(a: usize) -> bool {
    use windows_sys::Win32::System::Memory::{PAGE_EXECUTE, PAGE_EXECUTE_READ, PAGE_EXECUTE_WRITECOPY, PAGE_GUARD};
    let mut m: MEMORY_BASIC_INFORMATION = std::mem::zeroed();
    a > 0x10000 && VirtualQuery(a as *const _, &mut m, std::mem::size_of::<MEMORY_BASIC_INFORMATION>()) != 0
        && m.State == MEM_COMMIT && (m.Protect & PAGE_GUARD) == 0
        && (m.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0
}

/// Another mod's detour at `site` (a jump where the function's prologue should be): (where the site jumps to now, the
/// jump's kind, where it ends up, for the log). Followed through up to 4 jumps outside any module (hook libraries put a
/// relay page between). The end must be executable and not `hook_fn` (ours already there).
unsafe fn foreign_hook(site: usize, hook_fn: usize) -> Result<(usize, Kind, String), String> {
    let (first, kind) = jump_at(site).ok_or("no jump there")?;
    let mut end = first;
    for _ in 0..4 {
        if owner(end).is_some() { break; }
        match jump_at(end) { Some((next, _)) => end = next, None => break }
    }
    if end == hook_fn { return Err("it is our own hook".into()); }
    if !executable(first) || !executable(end) { return Err(format!("the jump leads to {end:#x}, which is not code")); }
    Ok((first, kind, owner(end).unwrap_or_else(|| format!("a code page of its own at {end:#x}"))))
}

/// `orig` for a chained detour: code that does what the site's jump did. A `jmp rel32` goes straight to its target
/// (no stub); a pointer jump reads its slot on every call, as the site's jump would (the other mod may retarget or
/// disable its hook through it); a register jump is copied (it is position-independent). Empty: no stub.
fn orig_stub(site: usize, stub: usize, kind: Kind) -> Vec<u8> {
    match kind {
        Kind::Rel => vec![],
        Kind::Slot(slot) => {
            let rel = slot as i64 - (stub as i64 + 6);
            if let Ok(rel) = i32::try_from(rel) {
                let mut c = vec![0xff, 0x25]; c.extend_from_slice(&rel.to_le_bytes()); c // jmp [rip+rel] (the same slot)
            } else {
                let mut c = vec![0x48, 0xb8]; c.extend_from_slice(&(slot as u64).to_le_bytes()); // mov rax, slot
                c.extend_from_slice(&[0xff, 0x20]); c                                              // jmp [rax]
            }
        }
        Kind::Reg(len) => unsafe { std::slice::from_raw_parts(site as *const u8, len).to_vec() },
    }
}

/// Detour `site` (whose first `prologue.len()` bytes are whole, position-independent instructions) into `hook_fn`,
/// using code space at `*at` on a page within rel32 reach: writes a trampoline (displaced prologue + jmp back, returned)
/// and an entry thunk (`mov r8, [rsp]` when `pass_ret`, so the hook sees its caller's return address as a 3rd argument;
/// then `mov rax, hook_fn; jmp rax`), and patches the site with a jmp to the thunk. No stack frame of ours is ever
/// live while game code runs, so stack walks and exceptions see only real frames. Records the patch in `patches`:
/// (site, bytes to put back, the function's own bytes there).
/// Another mod's detour already at the site (VISE's core and others hook the text lookup, issues #8/#10): ours goes in
/// front of it. Only its first 5 bytes are replaced (its jump back may land right after them), and `orig` does what its
/// jump did (orig_stub), so a call through `orig` runs its hook as if the game had called the function. Returns `orig`.
pub unsafe fn detour(at: &mut usize, site: usize, prologue: &[u8], hook_fn: usize, pass_ret: bool,
                     orig: &std::sync::atomic::AtomicUsize,
                     patches: &std::sync::Mutex<Vec<(usize, Vec<u8>, Vec<u8>)>>) -> Result<usize, String> {
    let cur = std::slice::from_raw_parts(site as *const u8, prologue.len()).to_vec();
    let chain = if cur == prologue { None } else {
        match foreign_hook(site, hook_fn) {
            Ok(x) => Some(x),
            Err(why) => return Err(format!("site {site:#x} has unexpected bytes {cur:02x?} ({why})")),
        }
    };
    let tramp = *at;
    let c = match chain {
        Some((_, kind, _)) => orig_stub(site, tramp, kind),
        None => {
            let mut c = prologue.to_vec();
            c.extend_from_slice(&[0xff, 0x25, 0, 0, 0, 0]); c.extend_from_slice(&((site + prologue.len()) as u64).to_le_bytes());
            c
        }
    };
    std::ptr::copy_nonoverlapping(c.as_ptr(), tramp as *mut u8, c.len());
    let thunk = tramp + ((c.len() + 15) & !15);
    let mut t: Vec<u8> = vec![];
    if pass_ret { t.extend_from_slice(&[0x4c, 0x8b, 0x04, 0x24]); } // mov r8, [rsp]
    t.extend_from_slice(&[0x48, 0xb8]); t.extend_from_slice(&(hook_fn as u64).to_le_bytes()); t.extend_from_slice(&[0xff, 0xe0]);
    std::ptr::copy_nonoverlapping(t.as_ptr(), thunk as *mut u8, t.len());
    *at = thunk + ((t.len() + 15) & !15);
    // the hook calls the original through `orig`: it must be set before the jump goes in (a game thread can enter the
    // hook the moment the prologue is patched)
    let to = match chain { Some((first, Kind::Rel, _)) => first, _ => tramp };
    orig.store(to, std::sync::atomic::Ordering::SeqCst);
    let n = if chain.is_some() { 5 } else { prologue.len() };
    patch_n(site, &cur[..n], &jmp_rel32(site, thunk, n))
        .map_err(|now| format!("site {site:#x} has unexpected bytes {now:02x?}"))?;
    patches.lock().unwrap().push((site, cur[..n].to_vec(), prologue[..n].to_vec()));
    if let Some((_, _, who)) = chain {
        crate::log(&format!("hook: {} was already hooked by another mod (it jumps to {who}); ours goes in front of it",
                            owner(site).unwrap_or_else(|| format!("{site:#x}"))));
    }
    Ok(to)
}

/// Replace a whole leaf function by `hook_fn`, which must do everything the function did (there is no trampoline back
/// into it). The function's `len` bytes are checked first against their SHA-256 (a build check: a function that differs
/// in any byte is not ours to replace; the repo holds no game code, only the hash); only its first 5 bytes then become a
/// jump to an entry thunk (`mov rax, hook_fn; jmp rax`) at `*at`. For functions whose prologue cannot be moved (a short
/// jump in it). Another mod's hook at the site fails the check: nothing is changed then. Recorded in `patches` as
/// `detour` does, so `undo_detours` puts the 5 bytes back.
pub unsafe fn replace(at: &mut usize, site: usize, len: usize, sha256: &[u8; 32], hook_fn: usize,
                      patches: &std::sync::Mutex<Vec<(usize, Vec<u8>, Vec<u8>)>>) -> Result<(), String> {
    use sha2::{Digest, Sha256};
    if len < 5 { return Err(format!("site {site:#x}: a function of {len} bytes is too short to replace")); }
    if !crate::probe::readable(site, len) { return Err(format!("site {site:#x} is not readable")); }
    let cur = std::slice::from_raw_parts(site as *const u8, len).to_vec();
    if Sha256::digest(&cur)[..] != sha256[..] {
        return Err(format!("site {site:#x} is not the expected function (its {len} bytes hash otherwise; first bytes {:02x?})", &cur[..len.min(8)]));
    }
    let body = cur;
    let thunk = *at;
    let mut t: Vec<u8> = vec![0x48, 0xb8]; t.extend_from_slice(&(hook_fn as u64).to_le_bytes()); t.extend_from_slice(&[0xff, 0xe0]);
    std::ptr::copy_nonoverlapping(t.as_ptr(), thunk as *mut u8, t.len());
    *at = thunk + ((t.len() + 15) & !15);
    patch_n(site, &body[..5], &jmp_rel32(site, thunk, 5)).map_err(|now| format!("site {site:#x} has unexpected bytes {now:02x?}"))?;
    patches.lock().unwrap().push((site, body[..5].to_vec(), body[..5].to_vec()));
    Ok(())
}

/// Undo detours recorded by `detour` (last first), then give in-flight calls time to leave our code. Where another
/// mod's hook was under ours and that mod has taken it out since (its function's own bytes are back), nothing is put
/// back: its jump would lead into code that may be gone.
pub unsafe fn undo_detours(patches: &std::sync::Mutex<Vec<(usize, Vec<u8>, Vec<u8>)>>) -> usize {
    let mut p = patches.lock().unwrap(); let mut n = 0;
    while let Some((site, back, clean)) = p.pop() {
        let cur = std::slice::from_raw_parts(site as *const u8, back.len()).to_vec();
        if cur == clean { n += 1; continue; }
        if patch_n(site, &cur, &back).is_ok() { n += 1; } else { crate::log(&format!("detour restore at {site:#x} FAILED")); }
    }
    drop(p);
    std::thread::sleep(std::time::Duration::from_millis(100));
    n
}
