// Adapted from c4k3ss/GTA-VI-Spotify-Radio v0.3.5 (MIT); see the repository root LICENSE.
use windows_sys::Win32::System::Memory::{VirtualQuery, MEMORY_BASIC_INFORMATION, MEM_COMMIT, PAGE_GUARD, PAGE_NOACCESS};

pub const FN_LOOKUP: usize = 0x4f66960;

pub unsafe fn readable(a: usize, n: usize) -> bool {
    let mut m: MEMORY_BASIC_INFORMATION = std::mem::zeroed();
    a > 0x10000 && VirtualQuery(a as *const _, &mut m, std::mem::size_of::<MEMORY_BASIC_INFORMATION>()) != 0 && m.State == MEM_COMMIT
        && (m.Protect & (PAGE_NOACCESS | PAGE_GUARD)) == 0 && (m.BaseAddress as usize + m.RegionSize) >= a + n
}
