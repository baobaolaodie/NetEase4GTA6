#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdio>
#include "audio_player.h"

int wmain(int argc, wchar_t** argv) {
    assert(argc == 5);
    std::atomic<uint64_t> ended{0};
    radio::AudioPlayer player;
    player.init(L"", [&](uint64_t generation) { ended = generation; });
    player.setAudible(true);
    float buffer[512];
    auto pull = [&]() {
        auto until = GetTickCount64() + 3000;
        do {
            const auto n = player.readPcm(buffer, 256);
            if (n) return n;
            Sleep(1);
        } while (GetTickCount64() < until && !ended);
        return 0u;
    };
    for (int i=1; i<argc-1; ++i) {
        ended = 0;
        assert(player.loadAndPlay(argv[i], true, 0, i));
        const auto got = pull();
        printf("input %d: %u frames, duration %lld ms\n", i, got, (long long)player.getDurationMs()); fflush(stdout);
        assert(got > 0 && player.getPositionMs() == got / 48);
        player.pause();
        buffer[0] = 1;
        assert(!player.readPcm(buffer, 256) && buffer[0] == 0);
        assert(player.seek(500));
        player.play();
        unsigned count = 0;
        while (auto n = pull()) {
            for (unsigned j=0; j<n*2; ++j) assert(std::isfinite(buffer[j]) && std::abs(buffer[j]) < 0.0001f);
            count += n; assert(count < 85000);
        }
        printf("seek 500ms: %u decoded frames, end=%llu\n", count, (unsigned long long)ended.load()); fflush(stdout);
        assert(ended == uint64_t(i) && count > 67400 && count < 77000);
    }
    ended = 0;
    // Verify unity gain and channel order across a full ring wrap.
    assert(player.loadAndPlay(argv[4], true, 0, 99));
    unsigned verified = 0;
    while (verified < 25000) {
        const auto n = pull();
        assert(n);
        for (unsigned i=0; i<n; ++i) {
            assert(std::abs(buffer[2*i] - 0.25f) < 1e-5f);
            assert(std::abs(buffer[2*i+1] + 0.5f) < 1e-5f);
        }
        verified += n;
    }
    assert(player.loadAndPlay(argv[1], true, 0, 100));
    assert(pull() && std::abs(buffer[0]) < 1e-5f && std::abs(buffer[1]) < 1e-5f);
    player.setAudible(false);
    assert(!player.readPcm(buffer,256));
    player.setAudible(true);
    assert(player.loadAndPlay(L"this-file-does-not-exist.flac", true, 0, 101));
    const auto limit = GetTickCount64() + 2000;
    while (!player.decodeFailed() && GetTickCount64() < limit) Sleep(5);
    assert(player.decodeFailed() && !player.readPcm(buffer, 256) && ended.load() == 0);
    player.shutdown();
    puts("PASS: decode, pause, seek, bounded pull, EOF and mute");
}
