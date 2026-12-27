#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "netease_radio/source.h"

extern "C" void test_mix_block(float* out);
extern "C" int test_station_policy();
extern "C" int ner_ui_attach();
extern "C" int ner_ui_language();
extern "C" unsigned ner_ui_state();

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
                assert(std::abs(b[i] - 0.125f) < 0.0001f);
                assert(std::abs(b[256+i] + 0.25f) < 0.0001f);
                assert(std::abs(b[512+i] + 0.0625f) < 0.0001f);
            }
            return;
        }
        if(GetTickCount64() >= deadline) { fprintf(stderr,"timed out: %s (actual: %s)\n",expected,title); abort(); }
        Sleep(5);
    }
}

int wmain(int argc, wchar_t** argv) {
    assert(argc == 2 && test_station_policy());
    assert(!ner_ui_attach() && ner_ui_language() == -1 && !ner_ui_state());
    char dir[2048]{};
    assert(WideCharToMultiByte(CP_UTF8,0,argv[1],-1,dir,sizeof dir,nullptr,nullptr));
    assert(ner_start(dir));
    silent(); ner_vehicle(1,1,0,0); pull("静音0");
    ner_command(1); silent(); ner_command(1); pull("静音0");
    ner_vehicle(1,1,1,0); silent();
    ner_vehicle(1,1,0,0); pull("静音0");
    ner_command(2); pull("静音1");
    ner_vehicle(0,0,0,1); assert(!ner_selected()); pull("静音1");
    ner_vehicle(0,0,0,0); silent();
    ner_vehicle(0,0,0,1); silent();
    ner_vehicle(1,1,0,0); pull("静音1");
    ner_vehicle(1,0,0,0); silent();
    ner_stop(); silent();
    assert(!GetModuleHandleW(L"ViceHook.dll") && !GetModuleHandleW(L"MFPlay.dll"));
    puts("PASS: C++ engine -> Rust mixer, L/R/mono, selection, controls, original-car tail, UTF-8, mute");
}
