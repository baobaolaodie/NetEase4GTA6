// Exercise the real private checkpoint implementation with synthetic state only.
// Build this TU instead of linking a second copy of radio_engine.cpp.
#include "../../src/core/radio_engine.cpp"
#include <cassert>

namespace radio {
using Timer = std::chrono::steady_clock;

void runCase(const std::string& dir, int mode, int step, bool changing) {
    EngineState state;
    state.dataDir = dir;
    state.inGame = state.started = true;
    state.useAudio = false;
    state.audible = true; // offsets below are the only clock, not elapsed benchmark time
    state.queueOwner = state.account.uid = 12345678;
    state.currentPlaylistId = "1234567890";
    state.currentIndex = 0;
    state.config.playMode = mode;
    state.queue.resize(200);
    for (int i=0;i<200;++i) {
        state.queue[i].id = 1000000000LL+i;
        state.queue[i].durationMs = 240000;
    }
    state.order.reset(200,0,12345);
    if (mode == MODE_SHUFFLE) {
        for (int i=0;i<128;++i) state.order.heard.push_back(i);
    }
    checkpoint(state); // warm up file creation and UTF-8 conversions
    assert(!state.resumeData.empty());
    std::vector<double> us;
    int writes=0; size_t bytes=0;
    for (int t=step;t<=3600;t+=step) {
        if (changing) state.offsetMs = (t % 240)*1000;
        const auto previous = state.resumeData;
        auto start=Timer::now();
        checkpoint(state);
        us.push_back(std::chrono::duration<double,std::micro>(Timer::now()-start).count());
        if (previous != state.resumeData) { ++writes; bytes+=state.resumeData.size(); }
    }
    assert(writes == (changing ? int(us.size()) : 0));
    assert(readTextFile(wideFromUtf8(dir+"playback.state"))==state.resumeData);
    std::sort(us.begin(),us.end());
    printf("%s %s interval=%ds checks=%zu writes=%d data=%zuB p50=%.2fus p95=%.2fus max=%.2fus total=%.2fms\n",
        mode==MODE_SHUFFLE ? "shuffle" : "list",changing?"moving":"fixed",step,
        us.size(),writes,bytes,us[us.size()/2],us[us.size()*95/100],us.back(),
        std::accumulate(us.begin(),us.end(),0.0)/1000);
}
}

int wmain(int argc,wchar_t** argv) {
    if(argc!=2 || !CreateDirectoryW(argv[1],nullptr)) return 2; // never use an existing profile
    const auto dir=radio::utf8FromWide(argv[1])+"\\";
    for (int mode : {radio::MODE_LIST_LOOP,radio::MODE_SHUFFLE}) {
        radio::runCase(dir,mode,5,true);
        radio::runCase(dir,mode,30,true);
        radio::runCase(dir,mode,5,false);
    }
}
