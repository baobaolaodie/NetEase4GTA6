#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include "radio_engine.h"
#include "netease_radio/source.h"

extern "C" void test_mix_block(float* out);
extern "C" int test_station_policy();
extern "C" int test_shared_audio();

static void silent() {
    float block[768]; std::fill_n(block,768,1.0f); test_mix_block(block);
    for (float f : block) assert(f == 0);
}

static void pull(const char* expected) {
    const auto deadline = GetTickCount64() + 4000;
    for (;;) {
        float b[768]; test_mix_block(b);
        char title[64]{}, artist[64]{};
        if (ner_track(title,64,artist,64) && !strcmp(title,expected) && b[0]!=0) {
            assert(!strcmp(artist,"Offline"));
            for (int i=0;i<256;++i) {
                assert(std::abs(b[i] - 0.25f) < 0.0001f);
                assert(std::abs(b[256+i] + 0.5f) < 0.0001f);
                assert(std::abs(b[512+i] + 0.125f) < 0.0001f);
            }
            return;
        }
        if(GetTickCount64() >= deadline) { fprintf(stderr,"timed out: %s (actual: %s)\n",expected,title); abort(); }
        Sleep(5);
    }
}

int wmain(int argc, wchar_t** argv) {
    assert((argc == 2 || argc == 3) && test_station_policy());
    char dir[2048]{};
    assert(WideCharToMultiByte(CP_UTF8,0,argv[1],-1,dir,sizeof dir,nullptr,nullptr));
    assert(ner_start(dir));
    assert(ner_station_language()==1);
    if (argc == 3) {
        assert(!wcscmp(argv[2], L"random"));
        const auto deadline = GetTickCount64()+4000;
        auto& engine = radio::RadioEngine::instance();
        while (!engine.getSnapshot().hasTrack && GetTickCount64() < deadline) Sleep(5);
        auto before = engine.getSnapshot();
        assert(before.hasTrack && !before.playing && before.posMs>=0 && before.posMs<before.durMs);
        const auto title = before.currentTrack.title;
        if (before.durMs - before.posMs <= 500) {
            // At the tail, consume the remaining partial block and expect natural advance.
            const auto next = "静音" + std::to_string((before.currentIndex + 1) % before.queueSize);
            ner_reception(1,0,0); pull(next.c_str());
        } else {
            ner_reception(1,0,0); pull(title.c_str());
            ner_reception(0,0,0); silent();
            const auto position = engine.getSnapshot().posMs;
            Sleep(100);
            ner_reception(1,0,0); pull(title.c_str());
            assert(engine.getSnapshot().posMs - position < 50);
        }
        ner_stop();
        printf("PASS: random in-bounds launch index=%d offset=%lld ms, session-only cursor\n",
               before.currentIndex, (long long)before.posMs);
        return 0;
    }
    silent(); ner_reception(1,0,0); pull("静音0");
    assert(test_shared_audio());
    puts("PASS: two receivers share one nonzero stereo block and advance once");
    ner_reception(1,1,0); silent();
    ner_reception(0,0,0); silent();
    ner_reception(1,0,0); pull("静音0");
    ner_reception(0,0,0); silent();
    Sleep(500); // No receiver, then the game requests our station again.
    ner_reception(1,0,0); pull("静音0");
    ner_reception(0,0,0); silent();
    ner_stop(); silent();
    assert(!GetModuleHandleW(L"ViceHook.dll") && !GetModuleHandleW(L"MFPlay.dll"));
    puts("PASS: registry, raw L/R/mono, freeze, mixer demand resumes after gap, UTF-8, mute");
}
