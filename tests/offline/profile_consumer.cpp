#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include "radio_engine.h"
#include "netease_api.h"

int wmain(int argc, wchar_t** argv) {
    assert(argc == 3);
    if (!wcscmp(argv[2], L"transfer")) {
        radio::NetEaseApi api;
        const auto path = std::wstring(argv[1]) + L"\\transfer.bin";
        const auto url = std::string("http://127.0.0.1:") + std::getenv("NER_OFFLINE_TEST_PORT") + "/bytes";
        assert(!api.downloadToFile(url, path, 65536));
        assert(GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES);
        assert(api.downloadToFile(url, path, 65537));
        return 0;
    }
    auto& engine = radio::RadioEngine::instance();
    bool ok = engine.start(radio::utf8FromWide(argv[1]), true, true);
    if (!wcscmp(argv[2], L"locked")) { assert(!ok); return 0; }
    assert(ok);
    auto deadline = GetTickCount64()+6000;
    for (;;) {
        auto s = engine.getSnapshot();
        if (s.authState == "ready" && !s.loading && s.hasTrack) {
            assert(s.account.uid == 52 && s.currentTrack.id == _wtoi64(argv[2]));
            assert(s.config.quality == 2 && s.config.playMode == 0 && !s.config.liveRadio);
            assert(s.config.stationLanguage == "zh-TW" && !s.playing);
            break;
        }
        assert(GetTickCount64() < deadline); Sleep(10);
    }
    engine.stop();
    puts("PASS: second process inherited verified profile, station and first track; no audio requested");
}
