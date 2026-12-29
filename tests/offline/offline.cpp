// Link the real engine and PCM decoder; all external requests use local fixtures.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "netease_api.h"
#include <atomic>
#include <thread>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>

namespace {
const char* const listId = "900029";
const int64_t base = 900100;
const int queueSize = 9;
std::atomic<int> lookups{0}, copies{0};
std::atomic<bool> holdPrefetch{false}, prefetchHeld{false}, prefetchCancelled{false};
std::atomic<bool> brokenSources{false}, earlyTune{false};
std::atomic<int> playlistReads{0}, accountReads{0};
bool failAccountOnce = false, failListOnce = false;
std::atomic<bool> holdNext{false}, held{false}, releaseGate{false};
std::wstring root;
radio::RadioEngine& engine = radio::RadioEngine::instance();

void require(bool value, const char* test) {
    if (!value) throw std::runtime_error(test);
}

template<class Predicate>
radio::Snapshot until(const char* test, Predicate done, unsigned limit = 4600) {
    const auto untilTime = GetTickCount64() + limit;
    do {
        const auto s = engine.getSnapshot();
        if (done(s)) return s;
        Sleep(20);
    } while (GetTickCount64() < untilTime);
    throw std::runtime_error(test);
}

radio::Snapshot playing(int index, int minPos = 50, unsigned timeout = 4600) {
    return until("playback did not reach requested track/offset", [=](const radio::Snapshot& s) {
        return s.playing && !s.loading && s.currentIndex == index &&
               s.currentTrack.id == base + index && s.posMs >= minPos;
    }, timeout);
}

void away(bool frozen, unsigned interval) {
    auto untilTime = GetTickCount64() + interval;
    do {
        engine.setReception(false, true, frozen);
        Sleep(25);
    } while (GetTickCount64() < untilTime);
    require(!engine.getSnapshot().playing, "sound active while away");
}

// Keep the synthetic request in flight until the test has changed the engine state.
bool waitForRelease() {
    held = true;
    const auto deadline = GetTickCount64() + 6000;
    while (!releaseGate && GetTickCount64() < deadline) Sleep(5);
    return releaseGate.load();
}

void checkNaturalEndAndBurst() {
    require(lookups == 0, "station started before tuning");
    engine.setReception(true, true);
    playing(0);
    until("next audio was not prepared before natural end", [](const radio::Snapshot& s) {
        return s.playing && s.currentIndex == 0 && copies == 2;
    });
    playing(1, 100, 6000);
    require(lookups == 2 && copies == 2, "natural end submitted duplicate requests");
    puts("PASS: prefetch hit on natural end, one lookup and one copy per track");

    int priorLookups = lookups.load(), priorCopies = copies.load();
    holdNext = true;
    engine.next();
    until("fake source did not reach gate", [](const radio::Snapshot&){return held.load();});
    for(int i=0; i<4; ++i) engine.next();
    releaseGate = true;
    const auto target = playing(6);
    require(target.posMs < 1200, "burst target did not start at the beginning");
    printf("burst: %d source lookups / %d file copies for 5 commands\n",
           lookups.load()-priorLookups, copies.load()-priorCopies);
    require(lookups - priorLookups == 2 && copies - priorCopies == 1, "queued obsolete intermediate tracks");
    puts("PASS: burst resolved to final target while first request was blocked");
}

void checkPauses() {
    engine.pause();
    auto paused = until("user pause failed", [](const radio::Snapshot& s){return !s.loading && !s.playing;});
    away(false, 900);
    engine.setReception(true, true);
    Sleep(300);
    require(!engine.getSnapshot().playing, "retune overrode user pause");
    engine.play();
    auto resumed = playing(6, int(paused.posMs)+30);
    require(resumed.posMs < paused.posMs+500, "manual pause advanced time");
    puts("PASS: manual pause retained across re-tune");

    auto start = playing(6, 300);
    printf("manual pause: paused=%lld resumed=%lld settled=%lld ms\n",
           (long long)paused.posMs, (long long)resumed.posMs, (long long)start.posMs);
    require(start.posMs < paused.posMs + 1200, "position jumped after manual resume");
    away(true, 1400);
    engine.setReception(true, true);
    auto end = playing(6, int(start.posMs)+30);
    printf("suspended: %lld -> %lld ms\n",(long long)start.posMs,(long long)end.posMs);
    require(end.posMs < start.posMs+500, "game pause counted as on-air time");
    puts("PASS: explicit game freeze excluded from elapsed time");
}

void checkRetuning() {
    held=false; releaseGate=false; holdNext=true;
    engine.playTrackAt(2);
    until("pending gate missing",[](const radio::Snapshot&){return held.load();});
    int initialCopies=copies.load();
    engine.setReception(false,true);
    releaseGate=true;
    away(false,800);
    require(initialCopies==copies && !engine.getSnapshot().playing,"stale download committed");
    engine.setReception(true,true);
    auto afterBuffer=playing(2);
    require(afterBuffer.posMs>650 && afterBuffer.posMs<1500,"buffering away progress lost");
    puts("PASS: pending request cancelled at retune; off-air progress kept");
    engine.playTrackAt(0);
    playing(0,80);
    away(false,2210);
    engine.setPlayMode(radio::MODE_SINGLE_LOOP);
    away(false,300);
    engine.setReception(true,true);
    playing(1,400);
    engine.setPlayMode(radio::MODE_LIST_LOOP);
    puts("PASS: old playback mode settled before mode change");
}

void checkRecovery() {
    engine.loadPlaylistAsync("empty",true);
    until("empty list ignored",[](const radio::Snapshot& s){return !s.loading && s.queueSize==0;});
    engine.next();
    require(!engine.getSnapshot().playing && engine.getQueue().empty(),"empty queue fell back");
    engine.loadPlaylistAsync(listId,true);
    playing(0);
    puts("PASS: empty queue silent and recoverable");
    // Catch the actual MFPlay end event before the automatic advance commits.
    playing(0, 1500);
    until("end boundary not observed", [](const radio::Snapshot& s){return !s.playing && !s.loading && s.currentIndex==0;});
    engine.next();
    playing(1,200);
    require(engine.getSnapshot().currentIndex==1,"double skip");
    puts("PASS: manual skip just after end event selected next only once");
    holdPrefetch = true;
    engine.playTrackAt(0);
    playing(0);
    until("late prefetch not started", [](const radio::Snapshot&){return prefetchHeld.load();});
    engine.setReception(false,true);
    until("stale prefetch not cancelled", [](const radio::Snapshot& s){
        return prefetchCancelled && !s.playing;
    });
    engine.playTrackAt(1);
    engine.setReception(true,true);
    playing(1);
    puts("PASS: retuning cancelled a pending prefetch without blocking playback");
    brokenSources=true;
    int prior=lookups.load();
    engine.next();
    until("missing fail stop", [&](const radio::Snapshot& s){return lookups-prior>=6 && !s.playing && !s.loading;});
    require(lookups-prior == 6,"unbounded skips");
    brokenSources=false;
    puts("PASS: six failed sources stopped, no infinite reload");
}

void checkClockAndShuffle() {
    engine.playTrackAt(0);
    auto a = playing(0, 130);
    require(a.posMs<1200, "track selection did not restart");
    int before = lookups.load();
    away(false, 2900);
    require(lookups==before, "unheard tracks fetched while away");
    engine.setReception(true,true);
    auto b=playing(1, 650);
    printf("clock: A at %lld, off-air 2900 -> B at %lld ms\n",(long long)a.posMs,(long long)b.posMs);
    require(b.posMs >= a.posMs+450 && b.posMs <= a.posMs+1600, "incorrect cross-track seek");
    puts("PASS: silent transition across track boundary");

    engine.setPlayMode(radio::MODE_SHUFFLE);
    engine.next();
    auto shuffled = until("shuffle advance", [](const radio::Snapshot& s){
        return !s.loading && s.currentIndex!=1 && s.playing && s.posMs>40;
    });
    engine.prev();
    playing(1);
    engine.next();
    playing(shuffled.currentIndex);
    puts("PASS: shuffle previous and forward replay the actual choices");
    engine.next();engine.next();engine.next();
    int finalIndex = engine.getSnapshot().currentIndex;
    playing(finalIndex);
    engine.prev(); playing(shuffled.currentIndex);
    engine.next(); playing(finalIndex);
    puts("PASS: shuffle navigation omits unplayed burst targets");
}

// Only the two running intervals should advance the off-air programme.
void checkPausedAway() {
    engine.setReception(true,true);
    auto heard = playing(0, 100);
    away(false, 250);
    engine.setReception(false,true,true);
    const auto paused = engine.getSnapshot();
    require(paused.currentIndex==0 && paused.posMs >= heard.posMs+210, "active time before pause lost");
    // Cross the former 5 s checkpoint boundary. No progress file should appear.
    Sleep(5300);
    const auto still = engine.getSnapshot();
    require(!still.playing && still.currentIndex==0 && still.posMs==paused.posMs, "off-air time advanced while frozen");
    away(true, 300); // loading after the menu: no intervening resume
    away(false, 250);
    engine.setReception(true,true);
    auto back = playing(0, int(paused.posMs)+200);
    require(back.posMs < paused.posMs+600 && lookups == 1, "wrong tune or redownload after pause");
    printf("PASS: away %lld -> paused %lld -> still %lld -> resumed %lld ms\n",
        (long long)heard.posMs,(long long)paused.posMs,(long long)still.posMs,(long long)back.posMs);
}

void checkDebouncedAwayClock() {
    const int priorLookups = lookups.load();
    const auto before = playing(6, 300).posMs;
    engine.setReception(false, true, false, 250);
    Sleep(300);
    engine.setReception(true, true);
    const auto resumed = playing(6, int(before + 430));
    require(resumed.posMs < before + 700 && lookups == priorLookups, "debounce lost off-air time or refetched current song");
    puts("PASS: debounce grace counted from first missed mixer callback without refetch");
}

void exercise() {
    checkNaturalEndAndBurst();
    checkPauses();
    checkDebouncedAwayClock();
    checkRetuning();
    checkRecovery();
    checkClockAndShuffle();
}

// Drive the real decoder at 10 ms per pull. Count missing frames after the
// first 2 s fixture, not the delay before the initial audio arrives.
void measureHandoff(bool pause, bool repeat) {
    using namespace std::chrono;
    until("fixture not ready", [](const radio::Snapshot& s){ return s.hasTrack && !s.loading; });
    require(!lookups && !copies, "audio requested before tuning");
    float block[960];
    const auto start = steady_clock::now();
    auto due = start;
    engine.setReception(true, true);
    int frames = 0, missing = 0, first = -1;
    bool frozen = false;
    while (steady_clock::now() - start < seconds(6)) {
        const int got = engine.readPcm(block, 480);
        if (got && first < 0) first = int(duration_cast<milliseconds>(steady_clock::now()-start).count());
        require(frames <= 96000, "fixture frame count mismatch");
        if (frames == 96000) {
            if (got) {
                require(engine.getSnapshot().currentIndex == (repeat ? 0 : 1), "wrong second track");
                require(lookups == (repeat ? 1 : 2) && copies == lookups.load(), "redundant audio transfer");
                printf("handoff pause=%d first=%dms missing=%dframes gap=%.2fms lookups=%d copies=%d\n",
                    int(pause), first, missing, missing/48.0, lookups.load(), copies.load());
                return;
            }
            missing += 480;
        }
        frames += got;
        if (pause && !frozen && frames >= 86400) {
            require(copies == 2, "next track was not prefetched");
            engine.setReception(false, true, true);
            std::this_thread::sleep_for(milliseconds(130));
            engine.setReception(true, true);
            frozen = true; due = steady_clock::now();
        }
        due += milliseconds(10);
        std::this_thread::sleep_until(due);
    }
    throw std::runtime_error("handoff timed out");
}

void checkSession() {
    const auto first = engine.getSnapshot();
    require(first.currentIndex==0 && first.posMs==0, "legacy checkpoint won over configured song");
    for(int i=0; i<72000; ++i) engine.setReception(false,true,false);
    require(playlistReads==1 && lookups==0 && copies==0,"idle control loop fetched network data");
    engine.setReception(true,true); playing(0,100);
    engine.setReception(false,true); engine.setReception(false,true,true);
    engine.setReception(false,true); engine.setReception(true,true); playing(0,150);
    require(playlistReads==1 && lookups==1, "station change refetched queue or current audio");
    puts("PASS: 72000 idle samples + retune: 1 playlist read and 1 on-demand audio lookup");
}
}  // namespace

namespace radio {
std::string utf8FromWide(const std::wstring& w) {
    int n=WideCharToMultiByte(CP_UTF8,0,w.c_str(),int(w.size()),nullptr,0,nullptr,nullptr);
    std::string out(n,0);
    if (n) WideCharToMultiByte(CP_UTF8,0,w.c_str(),int(w.size()),&out[0],n,nullptr,nullptr);
    return out;
}
std::wstring wideFromUtf8(const std::string& s) {
    int n=MultiByteToWideChar(CP_UTF8,0,s.c_str(),int(s.size()),nullptr,0);
    std::wstring out(n,0);
    if(n) MultiByteToWideChar(CP_UTF8,0,s.c_str(),int(s.size()),&out[0],n);
    return out;
}
void NetEaseApi::setCookie(const std::string& s) { cookie_ = s; }
std::string NetEaseApi::getCookie() const {return cookie_;}
AccountInfo NetEaseApi::getAccount() {
    AccountInfo acc;
    if (++accountReads == 1 && failAccountOnce) { acc.unavailable = true; return acc; }
    acc.loggedIn = cookie_ == "MUSIC_U=fixture"; acc.uid = acc.loggedIn ? 52 : 0; return acc;
}
bool NetEaseApi::qrCreateKey(std::string&,std::string&) {return false;}
QrCheckResult NetEaseApi::qrCheck(const std::string&,std::vector<std::string>&){return {};}
std::vector<Playlist> NetEaseApi::getUserPlaylists(int64_t) { return {}; }
bool NetEaseApi::getDailyRecommend(std::vector<Track>&,std::string&) {return false;}
bool NetEaseApi::getPersonalFM(std::vector<Track>&,std::string&) {return false;}
bool NetEaseApi::searchSongs(const std::string&,std::vector<Track>&,std::string&) {return false;}
bool NetEaseApi::getPlaylistTracks(const std::string& id,std::string& name, std::vector<Track>& q,std::string& err) {
#ifdef NER_TEST_SOURCE
    root = wideFromUtf8(engine.dataDir());
#endif
    if (++playlistReads == 1 && failListOnce) { err = "fixture offline"; return false; }
    if (earlyTune && !waitForRelease()) return false;
    if(id == "empty"){name="Blank";return true;}
    if(id != listId){err="unexpected playlist"; return false;}
    name="Offline";
    for (int i=0;i<queueSize;++i){
        Track t; t.id=base+i; t.title="静音" + std::to_string(i); t.artist="Offline";
        t.durationMs=i==0?2000:20000; q.push_back(t);
    }
    return true;
}
bool NetEaseApi::getSongUrl(int64_t id,int,std::string& url,int64_t& ms,std::string& type,
                            std::string&, const Cancelled& cancelled) {
    if (cancelled && cancelled()) return false;
    ++lookups;
    if(brokenSources) return false;
    if (holdNext.exchange(false) && !waitForRelease()) return false;
    ms=id==base?2000:20000; type="flac"; url=id==base?"short":"long";
    return true;
}
bool NetEaseApi::downloadToFile(const std::string& url, const std::wstring& dst, size_t, const Cancelled& cancelled) {
    if (dst.find(L"cur_next.tmp") != std::wstring::npos && holdPrefetch.exchange(false)) {
        prefetchHeld = true;
        const auto deadline = GetTickCount64() + 4000;
        while (GetTickCount64() < deadline) {
            if (cancelled && cancelled()) { prefetchCancelled = true; return false; }
            Sleep(5);
        }
        return false;
    }
    ++copies;
    if(url!="short" && url!="long") return false;
    return CopyFileW((root+wideFromUtf8(url)+L".flac").c_str(),dst.c_str(),FALSE)!=0;
}
}  // namespace radio

#ifndef NER_TEST_SOURCE
int main(int argc, char** argv) {
    if (argc != 3) return 2;
    const std::string profile = argv[1], scenario = argv[2];
    if (profile.size() != 32 || profile.find_first_not_of("0123456789abcdef") != std::string::npos) return 2;
    wchar_t path[MAX_PATH];
    const auto length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (!length || length >= MAX_PATH) return 2;
    root = path;
    root.resize(root.find_last_of(L"\\/") + 1);
    earlyTune = scenario == "early";
    failAccountOnce = scenario == "accountRecovery";
    failListOnce = scenario == "listRecovery";
    if (!engine.start(radio::utf8FromWide(root) + profile, true, true)) return 3;
    if (scenario == "handoff" || scenario == "handoffPause" || scenario == "repeat") {
        try { measureHandoff(scenario == "handoffPause", scenario == "repeat"); }
        catch (const std::exception& e) { fprintf(stderr,"%s\n", e.what()); engine.stop(); return 1; }
        engine.stop(); return 0;
    }
    std::atomic<bool> done{false};
    std::thread consumer([&] {
        float block[960];
        auto at = std::chrono::steady_clock::now();
        while (!done) {
            engine.readPcm(block,480);
            at += std::chrono::milliseconds(10);
            std::this_thread::sleep_until(at);
        }
    });
    try {
        if (failAccountOnce || failListOnce) {
            until("missing startup error", [](const radio::Snapshot& s) {
                return failAccountOnce ? s.authState == "offline" : s.statusHint == "fixture offline";
            });
            engine.setReception(true, true);
            engine.setReception(false, true, true);
            Sleep(1250);
            require(accountReads == 1 && playlistReads == int(failListOnce) && !lookups, "retried while frozen");
            engine.setReception(true, true);
        }
        if (earlyTune) {
            until("playlist gate missing", [](const radio::Snapshot&){ return held.load(); });
            engine.setReception(true, true);
            releaseGate = true;
        }
        until("synthetic playlist not loaded", [](const radio::Snapshot& s){
            return !s.loading && s.currentPlaylistId == listId && s.queueSize == queueSize;
        });
        if (failAccountOnce || failListOnce) {
            playing(0);
            require(accountReads == 1 + int(failAccountOnce) && playlistReads == 1 + int(failListOnce)
                    && lookups == 1, "repeated successful request on recovery");
            printf("PASS: %s, no requests while frozen, one audio lookup\n", scenario.c_str());
        } else if (earlyTune) {
            playing(0);
            require(lookups == 1, "double load on first tune");
            puts("PASS: tuned before playlist arrival");
        } else if (scenario == "exercise") exercise();
        else if (scenario == "pausedAway") checkPausedAway();
        else if (scenario == "session") checkSession();
        else throw std::runtime_error("unknown scenario");
        done=true; consumer.join(); engine.stop();
        return 0;
    } catch (const std::exception& ex) {
        releaseGate=true;
        auto s=engine.getSnapshot();
        fprintf(stderr,"FAIL: %s (index=%d, playing=%d, loading=%d, pos=%lld, lookups=%d, copies=%d, status=%s)\n",
                ex.what(),s.currentIndex,s.playing,s.loading,(long long)s.posMs,lookups.load(),copies.load(),s.statusHint.c_str());
        done=true; consumer.join(); engine.stop();
        return 1;
    }
}
#endif
