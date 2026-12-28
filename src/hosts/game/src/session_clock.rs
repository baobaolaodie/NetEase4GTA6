//! Read-only clock signals for the supported 1.0.2.1 image, not the launcher window.
//! Field meanings: 0x000NULL/vicehook v0.35.0 src/patterns.cpp:608-617,
//! src/gamestate.cpp:45-55. No dependency on its SDK, threads or DLL.
use crate::probe;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Phase { Running, Paused, Loading, Unavailable }

pub struct SessionClock {
    pause_pair: *const u8,
    requests: *const u8,
    loading: *const u32,
}

impl SessionClock {
    // Called once, after the game signature and PE timestamp have both been checked.
    // The image remains mapped for this control thread’s entire lifetime.
    pub unsafe fn bind(base: usize, size: usize) -> Option<Self> {
        let field = |offset: usize, bytes: usize| {
            if offset.checked_add(bytes)? > size { return None; }
            let ptr = base.checked_add(offset)?;
            if !probe::readable(ptr, bytes) { return None; }
            Some(ptr)
        };
        let loading = field(0x7453ED0, 4)?;
        if loading % 4 != 0 { return None; }
        Some(Self {
            pause_pair: field(0xABBE2E0, 2)? as *const u8,
            requests: field(0x7446278, 1)? as *const u8,
            loading: loading as *const u32,
        })
    }

    pub fn phase(&self) -> Phase {
        // Any nonzero pause request counts, not just a particular menu key.
        unsafe {
            if self.loading.read_volatile() != 0 { return Phase::Loading; }
            let pause = self.pause_pair.read_volatile() | self.pause_pair.add(1).read_volatile()
                | self.requests.read_volatile();
            if pause != 0 { Phase::Paused } else { Phase::Running }
        }
    }
}

#[cfg(feature = "offline")]
pub fn check() -> bool {
    let mut pair = [0u8; 2];
    let requests = std::cell::Cell::new(0u8);
    let loading = std::cell::Cell::new(0u32);
    let state = SessionClock { pause_pair: pair.as_mut_ptr(), requests: requests.as_ptr(), loading: loading.as_ptr() };
    if unsafe { SessionClock::bind(0, 1024) }.is_some() || state.phase() != Phase::Running { return false; }
    for i in 0..2 {
        pair[i] = 1;
        if state.phase() != Phase::Paused { return false; }
        pair[i] = 0;
    }
    requests.set(0x80);
    if state.phase() != Phase::Paused { return false; }
    loading.set(0x100);
    if state.phase() != Phase::Loading { return false; }
    requests.set(0);
    if state.phase() != Phase::Loading { return false; }
    loading.set(0);
    if state.phase() != Phase::Running { return false; }
    let t = std::time::Instant::now();
    for _ in 0..1_000_000 { std::hint::black_box(state.phase()); }
    println!("PASS: pause bits and loading transitions, 1M local flag samples: {:?}", t.elapsed());
    true
}
