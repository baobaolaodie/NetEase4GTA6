#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cassert>
#include <cstdio>
#include "radio_engine.h"
#include "netease_api.h"

int wmain(int argc, wchar_t** argv) {
    assert(argc == 3);
    auto& engine = radio::RadioEngine::instance();
    bool ok = engine.start(radio::utf8FromWide(argv[1]), true, true);
    if (!wcscmp(argv[2], L"locked")) { assert(!ok); return 0; }
    assert(ok);
    auto deadline = GetTickCount64()+6000;
    for (;;) {
        auto s = engine.getSnapshot();
        if (s.authState == "ready" && !s.loading && s.hasTrack) {
            assert(s.account.uid == 52 && s.currentTrack.id == _wtoi64(argv[2]));
            assert(s.config.quality == 2 && s.config.playMode == 0 && !s.config.pauseOnExit);
            assert(s.config.stationLanguage == "zh-TW" && !s.playing);
            break;
        }
        assert(GetTickCount64() < deadline); Sleep(10);
    }
    engine.stop();
    puts("PASS: second process inherited verified profile, station and first track; no audio requested");
}
