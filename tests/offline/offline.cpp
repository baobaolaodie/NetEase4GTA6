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
std::atomic<bool> freezeSignal{false}, brokenSources{false}, earlyTune{false};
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
    puts("PASS: simulated game pause excluded from clock");
    freezeSignal = true;
    until("observer missed pause with stopped script",[](const radio::Snapshot& s){return !s.playing;});
    const auto stopped = engine.getSnapshot().posMs;
    Sleep(750);
    freezeSignal = false;
    engine.setReception(true,true);
    const auto afterFreeze = playing(6,int(stopped)+35);
    require(afterFreeze.posMs-stopped<400,"thread pause advanced");
    puts("PASS: pause observer stopped audio without any script calls");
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
    const auto frozenAt = GetTickCount64();
    engine.setReception(false,true,true);
    const auto saved = radio::wideFromUtf8(engine.dataDir()+"playback.state");
    until("no checkpoint on freeze", [&](const radio::Snapshot&) {
        return GetFileAttributesW(saved.c_str()) != INVALID_FILE_ATTRIBUTES;
    }, 1500);
    const auto delay = GetTickCount64()-frozenAt;
    const auto paused = engine.getSnapshot();
    require(paused.currentIndex==0 && paused.posMs >= heard.posMs+210, "active time before pause lost");
    // No script frames arrive while paused; the background save interval must not restart time.
    Sleep(5300);
    const auto still = engine.getSnapshot();
    require(!still.playing && still.currentIndex==0 && still.posMs==paused.posMs, "off-air time advanced while frozen");
    away(true, 300); // loading after the menu: no intervening resume
    away(false, 250);
    engine.setReception(true,true);
    auto back = playing(0, int(paused.posMs)+200);
    require(back.posMs < paused.posMs+600 && lookups == 1, "wrong tune or redownload after pause");
    printf("PASS: away %lld -> paused %lld -> still %lld -> resumed %lld ms; checkpoint observed at %llu ms\n",
        (long long)heard.posMs,(long long)paused.posMs,(long long)still.posMs,(long long)back.posMs,delay);
}

// Simulate a runtime ending the process without a plugin shutdown callback.
void leaveWithoutStop() {
    engine.setReception(true,true);
    engine.playTrackAt(4);
    playing(4, 1550);
    engine.setReception(false,true,true);
    const auto file = radio::wideFromUtf8(engine.dataDir()+"playback.state");
    until("freeze was not saved", [&](const radio::Snapshot&) {
        return GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES;
    }, 1500);
    puts("PASS: leaving test process without RadioEngine::stop after pause checkpoint");
    fflush(stdout);
    std::_Exit(0);
}

void exerciseAndSave() {
    checkNaturalEndAndBurst();
    checkPauses();
    checkRetuning();
    checkRecovery();
    checkClockAndShuffle();
    engine.setPlayMode(radio::MODE_LIST_LOOP);
    engine.playTrackAt(4);
    auto saved = playing(4,1700);
    printf("before stop: index=4 pos=%lld ms\n", (long long)saved.posMs);
    require(saved.posMs < 2300, "cursor changed before stop");
}

void restart() {
    require(engine.getSnapshot().currentIndex==4, "restored wrong queue position");
    engine.setReception(true,true);
    auto s=playing(4);
    printf("after process restart: index=%d pos=%lld ms\n",s.currentIndex,(long long)s.posMs);
    require(s.posMs>=1350 && s.posMs<2700, "saved cursor lost or offline time counted");
    puts("PASS: second process restored item and progress without counting closed time");
}

void saveShuffle() {
    require(engine.getConfig().playMode == radio::MODE_SHUFFLE, "missing desktop shuffle selection");
    engine.setReception(true, true);
    playing(0);
    engine.next();
    until("shuffle", [](const radio::Snapshot& s){ return s.currentIndex != 0 && s.playing; });
    engine.pause();
    printf("shuffle stop index=%d\n", engine.getSnapshot().currentIndex);
}

void resumeShuffle() {
    const auto s = engine.getSnapshot();
    require(s.config.playMode == radio::MODE_SHUFFLE && s.currentIndex > 0, "shuffle restart lost slot");
    engine.setReception(true, true);
    Sleep(280);
    require(!engine.getSnapshot().playing && lookups == 0, "restarted against manual pause");
    engine.prev();
    playing(0);
    engine.next();
    playing(s.currentIndex);
    puts("PASS: shuffle round and manual pause survived restart");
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
    AccountInfo acc; acc.loggedIn = cookie_ == "MUSIC_U=fixture"; acc.uid = acc.loggedIn ? 52 : 0; return acc;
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
    engine.setFreezeQuery([](){ return freezeSignal.load(); });
    earlyTune = scenario == "early";
    if (!engine.start(radio::utf8FromWide(root) + profile, true, true)) return 3;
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
        if (earlyTune) {
            until("playlist gate missing", [](const radio::Snapshot&){ return held.load(); });
            engine.setReception(true, true);
            releaseGate = true;
        }
        until("synthetic playlist not loaded", [](const radio::Snapshot& s){
            return !s.loading && s.currentPlaylistId == listId && s.queueSize == queueSize;
        });
        if (earlyTune) {
            playing(0);
            require(lookups == 1, "double load on first tune");
            puts("PASS: tuned before playlist arrival");
        } else if (scenario == "exercise") exerciseAndSave();
        else if (scenario == "pausedAway") checkPausedAway();
        else if (scenario == "noStop") leaveWithoutStop();
        else if (scenario == "restart") restart();
        else if (scenario == "saveShuffle") saveShuffle();
        else if (scenario == "resumeShuffle") resumeShuffle();
        else if (scenario == "clean") {
            const auto s = engine.getSnapshot();
            require(s.currentIndex == 0 && s.posMs == 0 && !s.playing, "invalid state was used");
            puts("PASS: invalid or mismatched restart state ignored");
        } else throw std::runtime_error("unknown scenario");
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
