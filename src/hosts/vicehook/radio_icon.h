#pragma once

#include <windows.h>
#include <cstdint>

namespace radio {

// Script-thread only. ViceHook releases the dictionary and picture on plugin reload.
struct RadioIcon {
    using Load = int (*)(const char*);
    using Map = BOOL (*)(uint64_t, const char*, const char*);
    using Set = BOOL (*)(uint32_t, uint64_t);
    using Restore = void (*)(uint64_t);

    Load load = nullptr;
    Map map = nullptr;
    Set set = nullptr;
    Restore restore = nullptr;

    void bind(HMODULE vh) {
        if (!vh) return;
        load = reinterpret_cast<Load>(GetProcAddress(vh, "pictureDictionaryLoad"));
        map = reinterpret_cast<Map>(GetProcAddress(vh, "uiPictureSwap"));
        set = reinterpret_cast<Set>(GetProcAddress(vh, "radioStationIcon"));
        restore = reinterpret_cast<Restore>(GetProcAddress(vh, "uiPictureRestore"));
    }

    // Return a diagnostic once, not on every poll. A missing stream cannot be added mid-session.
    const char* poll(uint32_t station, uint64_t now) {
        if (!station || finished) return nullptr;
        finished = true;
        if (!load || !map || !set || !restore)
            return "[NetEaseRadio] Wheel icon unavailable: missing ViceHook picture API.";
        constexpr auto dictionary = "netease_radio_bd";
        // name64("netease_radio_bd_wheel"); never remap a stock radio or phone key.
        constexpr uint64_t key = 0x60CEEE3478BCB5AEull;
        const int state = load(dictionary);
        if (state < 0)
            return "[NetEaseRadio] No netease_radio_bd.ztd registered; keeping default icon.";
        if (state == 0) {
            if (!deadline) deadline = now + 15000;
            if (now >= deadline) return "[NetEaseRadio] Wheel icon dictionary timed out.";
            finished = false;
            return nullptr;
        }
        if (!map(key, dictionary, "netease_radio_bd_wheel"))
            return "[NetEaseRadio] Custom picture mapping rejected.";
        if (!set(station, key)) {
            restore(key);
            return "[NetEaseRadio] Wheel icon rejected; private picture mapping removed.";
        }
        return "[NetEaseRadio] Wheel icon assigned; visibility not verified by API.";
    }

private:
    uint64_t deadline = 0;
    bool finished = false;
};

}  // namespace radio
