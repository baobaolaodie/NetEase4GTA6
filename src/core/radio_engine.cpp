#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef WINVER
#define WINVER 0x0A00
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <queue>
#include <random>
#include <sstream>
#include <thread>

#include "audio_player.h"
#include "netease_api.h"
#include "radio_engine.h"
#include "radio_policy.h"

namespace radio {

namespace {

void ensureDirTree(const std::wstring& dir) {
    if (dir.empty()) return;
    size_t pos = 0;
    if (dir.size() >= 2 && dir[1] == L':') pos = 3;
    while ((pos = dir.find(L'\\', pos)) != std::wstring::npos) {
        CreateDirectoryW(dir.substr(0, pos).c_str(), nullptr);
        ++pos;
    }
    CreateDirectoryW(dir.c_str(), nullptr);
}

std::string normalizeDir(std::string d) {
    for (auto& c : d) if (c == '/') c = '\\';
    if (!d.empty() && d.back() != '\\') d.push_back('\\');
    return d;
}

std::string readTextFile(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    DWORD sz = GetFileSize(h, nullptr);
    std::string out;
    if (sz > 0 && sz < (4u << 20)) {
        out.resize(sz);
        DWORD rd = 0;
        if (ReadFile(h, &out[0], sz, &rd, nullptr)) out.resize(rd);
        else out.clear();
    }
    CloseHandle(h);
    return out;
}

bool writeTextFile(const std::wstring& path, const std::string& content) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wr = 0;
    const bool ok = WriteFile(h, content.data(), static_cast<DWORD>(content.size()), &wr, nullptr) && wr == content.size();
    CloseHandle(h);
    return ok;
}

bool atomicWrite(const std::wstring& path, const std::string& value) {
    const auto temp = path + L".tmp";
    if (writeTextFile(temp, value) && MoveFileExW(temp.c_str(), path.c_str(),
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(temp.c_str());
    return false;
}

struct NextAudio {
    uint64_t generation = 0;
    int64_t owner = 0;
    int64_t song = 0;
    int quality = 0;
    int64_t duration = 0;
    std::string type;
};

struct EngineState {
    std::mutex mu;
    std::string dataDir;
    std::string cacheDir;
    std::wstring cacheDirW;
    NetEaseApi api;
    HANDLE profileLock = INVALID_HANDLE_VALUE;
    std::string authState = "checking";
    bool inGame = false;
    uint64_t authRevision = 0;
    std::string qrKey;
    AudioPlayer audio;
    bool useAudio = true;

    Config config;
    AccountInfo account;
    std::vector<Playlist> playlists;
    std::vector<Track> queue;
    int currentIndex = -1;
    std::string currentPlaylistId;
    std::string currentPlaylistName;
    bool loading = false;
    bool audioLoaded = false;
    bool seekOnResume = false;
    int64_t apiDurMs = 0;
    bool audible = false;
    bool userPaused = false;
    bool frozen = false;
    bool started = false;
    bool refillFM = false;
    int64_t offsetMs = 0;
    uint64_t leftAt = 0;
    PlayOrder order;
    int64_t queueOwner = 0;
    uint64_t playlistRequest = 0;
    uint64_t lastPause = 0;
    bool autoStart = false;
    bool retryStartup = false;
    std::string statusHint = "正在初始化...";
    int activeWebPort = 16380;
    int audioSlot = 0;
    NextAudio nextAudio;
    std::atomic<uint64_t> prefetchEpoch{0};
    std::mt19937 rng{std::random_device{}()};

    std::mutex qMu;
    std::condition_variable qCv;
    std::queue<std::function<void()>> tasks;
    std::atomic<bool> running{false};
    std::atomic<uint64_t> playGen{1};
    std::atomic<uint64_t> mediaGen{0};
    std::thread worker;
};

// Unbiased interrupt time excludes suspend/hibernate. Only count active gameplay.
uint64_t clockMs() {
    ULONGLONG ticks = 0;
    return QueryUnbiasedInterruptTime(&ticks) ? ticks / 10000 : GetTickCount64();
}

// Called under st.mu. The paused device position must never overwrite a virtual cursor.
void capturePosition(EngineState& st) {
    if (!st.audible || !st.audioLoaded || !st.useAudio || st.seekOnResume || st.currentIndex < 0) return;
    if (st.config.playMode == MODE_SHUFFLE && st.audio.isPlaying()) st.order.remember();
    const auto length = st.audio.getDurationMs();
    if (length > 0) st.queue[st.currentIndex].durationMs = length;
    if (st.audio.isPlaying() || st.audio.isPaused()) st.offsetMs = st.audio.getPositionMs();
}

void settle(EngineState& st, uint64_t now) {
    if (st.leftAt && now > st.leftAt && !st.refillFM) {
        const auto cur = advanceClock(st.queue, {st.currentIndex, st.offsetMs},
            static_cast<int64_t>(now - st.leftAt), st.config.playMode, st.currentPlaylistId == "fm", st.order);
        if (cur.index != st.currentIndex) st.audioLoaded = false;
        else if (st.audioLoaded && cur.offset != st.offsetMs) st.seekOnResume = true;
        if (cur.index < 0) st.refillFM = true;
        else st.currentIndex = cur.index;
        st.offsetMs = cur.offset;
    }
    st.leftAt = 0;
}

void armClock(EngineState& st, uint64_t now) {
    if (!st.audible && !st.frozen && st.started && !st.userPaused &&
        st.config.liveRadio && !st.refillFM) st.leftAt = now;
}

void selectTrack(EngineState& st, int index) {
    st.currentIndex = index;
    st.audioLoaded = false;
    st.offsetMs = 0;
    st.refillFM = false;
    st.leftAt = 0;
    st.userPaused = false;
    st.started = true;
    st.apiDurMs = st.queue[index].durationMs;
    st.loading = st.audible;
    if (!st.audible) st.statusHint = "已选曲，等待收听网易云电台";
    armClock(st, clockMs());
}


EngineState& S() {
#ifdef NER_GAME_HOST
    // Process teardown may bypass stop(). Never destroy joinable threads under the
    // Windows loader lock. Explicit stop before a live unload is still required.
    struct Owner {
        EngineState* state = new EngineState;
        ~Owner() {
            if (!state->running && !state->worker.joinable()) delete state;
        }
    };
    static Owner owner;
    return *owner.state;
#else
    static EngineState s;
    return s;
#endif
}

// The existing task worker schedules one speculative job. The transfer itself
// must not block explicit play requests or cancellation on a slow network.
struct Prefetch {
    std::future<void> job;
    uint64_t attempted = 0;
    uint64_t observed = 0;
    uint64_t checkAt = 0;

    std::chrono::milliseconds delay(uint64_t generation) const {
        const auto now = clockMs();
        if (generation != observed || now >= checkAt) return std::chrono::milliseconds(250);
        return std::chrono::milliseconds(checkAt - now);
    }

    void poll(EngineState& st, uint64_t now) {
        const uint64_t gen = st.playGen;
        if (gen == attempted || (gen == observed && now < checkAt)) return;
        checkAt = now + 250;
        if (job.valid() && job.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) return;
        NextAudio next;
        uint64_t epoch;
        {
            std::lock_guard<std::mutex> lk(st.mu);
            if (!st.running || gen != st.playGen || !st.autoStart ||
                st.nextAudio.generation || st.config.playMode == MODE_SINGLE_LOOP ||
                !st.audioLoaded || st.loading || st.frozen || st.userPaused || st.seekOnResume ||
                st.queue.size() < 2 || st.queueOwner != st.account.uid || !st.audio.isPlaying()) return;
            if (observed != gen) { observed = gen; checkAt = now + 500; return; }
            const auto duration = st.audio.getDurationMs();
            const auto remaining = duration - st.audio.getPositionMs();
            if (remaining <= 0) return;
            const auto untilWindow = remaining - (std::min)(int64_t(12000), duration / 3);
            if (untilWindow > 0) {
                // Consumption cannot outrun normal playback for long. A new track or seek
                // changes generation and interrupts this wait via the foreground queue.
                checkAt = now + (std::min)(untilWindow, int64_t(5000));
                return;
            }
            attempted = gen;
            auto preview = st.order; // Never mutate the real shuffle bag or listening history.
            const int idx = preview.navigate(st.currentIndex, int(st.queue.size()), st.config.playMode,
                                             st.currentPlaylistId == "fm", 1);
            if (idx < 0) return;
            next.generation = gen;
            next.owner = st.queueOwner;
            next.song = st.queue[idx].id;
            next.quality = st.config.quality;
            epoch = st.prefetchEpoch;
        }
        job = std::async(std::launch::async, [&st, next, epoch]() mutable {
            const auto cancelled = [&] {
                return !st.running || next.generation != st.playGen || epoch != st.prefetchEpoch;
            };
            std::string url, error;
            if (cancelled() || !st.api.getSongUrl(next.song, next.quality, url, next.duration, next.type, error, cancelled)) return;
            const auto path = st.cacheDirW + L"cur_next.tmp";
            if (cancelled() || !st.api.downloadToFile(url, path, 80u << 20, cancelled)) return;
            {
                std::lock_guard<std::mutex> lk(st.mu);
                if (!cancelled()) { st.nextAudio = std::move(next); return; }
            }
            DeleteFileW(path.c_str());
        });
    }
};

std::wstring extension(const std::string& type) {
    if (type == "flac") return L".flac";
    if (type == "m4a" || type == "aac") return L".m4a";
    return L".mp3";
}

void postTask(std::function<void()> fn) {
    auto& st = S();
    {
        std::lock_guard<std::mutex> lk(st.qMu);
        if (!st.running.load()) return;
        st.tasks.push(std::move(fn));
    }
    st.qCv.notify_all();
}

std::vector<Playlist> buildBuiltinPlaylists(bool loggedIn, const std::vector<Playlist>& userLists) {
    std::vector<Playlist> out;
    if (loggedIn) {
        out.push_back({"daily", "每日推荐歌曲", "", 30, true});
        out.push_back({"fm", "私人 FM", "", 0, true});
    }
    for (const auto& p : userLists) out.push_back(p);
    out.push_back({"3778678", "网易云热歌榜", "", 200, true});
    out.push_back({"3779629", "网易云新歌榜", "", 100, true});
    out.push_back({"19723756", "网易云飙升榜", "", 100, true});
    return out;
}

}  // namespace

RadioEngine& RadioEngine::instance() {
    static RadioEngine inst;
    return inst;
}

void RadioEngine::log(const std::string& msg) {
    auto& st = S();
    if (st.dataDir.empty()) return;
    SYSTEMTIME t{};
    GetLocalTime(&t);
    char prefix[64];
    snprintf(prefix, sizeof prefix, "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    std::string line = std::string(prefix) + msg + "\r\n";
    std::wstring path = wideFromUtf8(st.dataDir + "NetEaseRadio.log");
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD wr = 0;
        WriteFile(h, line.data(), static_cast<DWORD>(line.size()), &wr, nullptr);
        CloseHandle(h);
    }
}

std::string RadioEngine::dataDir() const {
    std::lock_guard<std::mutex> lk(S().mu);
    return S().dataDir;
}

std::string RadioEngine::cacheDir() const {
    std::lock_guard<std::mutex> lk(S().mu);
    return S().cacheDir;
}

bool RadioEngine::start(const std::string& dataDirIn, bool startAudio, bool inGame) {
    auto& st = S();
    if (dataDirIn.empty() || st.running.exchange(true)) return false;
    // The optional console and the DLL share a profile. Claim it before cleaning caches.
    const auto dir = wideFromUtf8(normalizeDir(dataDirIn));
    ensureDirTree(dir);
    st.profileLock = CreateFileW((dir + L"profile.lock").c_str(), GENERIC_WRITE, 0, nullptr,
                                 OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (st.profileLock == INVALID_HANDLE_VALUE) { st.running = false; return false; }

    {
        std::lock_guard<std::mutex> lk(st.mu);
        st.dataDir = normalizeDir(dataDirIn);
        st.cacheDir = st.dataDir + "cache\\";
        st.cacheDirW = wideFromUtf8(st.cacheDir);
        st.useAudio = startAudio;
        st.inGame = inGame;
        st.audible = false;
        st.autoStart = false;
        st.retryStartup = false;
        st.authState = "checking";
        st.qrKey.clear();
        ++st.authRevision;
        st.account = {};
        st.api.setCookie("");
        st.playlists = buildBuiltinPlaylists(false, {});
        st.currentPlaylistId.clear();
        st.currentPlaylistName.clear();
        st.nextAudio = {};
        st.started = st.frozen = st.refillFM = st.audioLoaded = st.loading = false;
        st.queue.clear();
        st.currentIndex = -1;
        st.playlistRequest = 0;
        st.offsetMs = 0;
        st.userPaused = false;
        st.leftAt = 0;
        if (startAudio) ensureDirTree(st.cacheDirW);
        WIN32_FIND_DATAW fd{};
        HANDLE hf = INVALID_HANDLE_VALUE;
        if (startAudio) hf = FindFirstFileW((st.cacheDirW + L"cur_*").c_str(), &fd);
        if (hf != INVALID_HANDLE_VALUE) {
            do { DeleteFileW((st.cacheDirW + fd.cFileName).c_str()); } while (FindNextFileW(hf, &fd));
            FindClose(hf);
        }
    }

    loadConfig();
    loadCookieFile();
    log(inGame ? "Radio engine started" : "Configuration tool started");

    if (startAudio) {
        st.audio.init(st.cacheDirW, [this](uint64_t item) {
#ifdef NER_GAME_HOST
            // The native wheel cannot issue a manual next/previous command.
            postTask([this, item]() { stepTrack(1, item); });
#else
            const auto change = S().playGen.load();
            postTask([this, item, change]() {
                // Manual navigation takes priority over a nearly simultaneous end event.
                auto& state = S();
                std::unique_lock<std::mutex> lk(state.qMu);
                if (state.qCv.wait_for(lk, std::chrono::milliseconds(100), [&]() {
                    return state.playGen.load() != change || !state.running.load();
                })) return;
                lk.unlock();
                stepTrack(1, item);
            });
#endif
        });
        st.audio.setAudible(false);
    }

    st.playlistRequest = 1;
    st.worker = std::thread([this]() { this->workerLoop(); });

    const uint64_t revision = st.authRevision;
    postTask([this, revision] { refreshAccount(revision, 1, true); });
    return true;
}

void RadioEngine::stop() {
    auto& st = S();
    if (!st.running.exchange(false)) return;
    st.playGen.fetch_add(1);
    st.qCv.notify_all();
    if (st.worker.joinable()) st.worker.join();
    if (st.useAudio) st.audio.shutdown();
    log("NetEaseRadio engine stopped.");
    if (st.profileLock != INVALID_HANDLE_VALUE) {
        CloseHandle(st.profileLock);
        st.profileLock = INVALID_HANDLE_VALUE;
    }
}

void RadioEngine::workerLoop() {
    auto& st = S();
    Prefetch prefetch;
    // Only the first, failed game queue can be retried. Never refresh a loaded playlist.
    constexpr int retrySeconds[] = {1, 3, 9};
    unsigned attempts = 0;
    uint64_t retryGen = 0;
    while (true) {
        bool schedule = false, retry = false;
        if (st.useAudio) {
            std::lock_guard<std::mutex> lock(st.mu);
            if (retryGen != st.playGen) { retryGen = st.playGen; attempts = 0; }
            retry = st.retryStartup && st.autoStart && !st.userPaused && !st.frozen &&
                attempts < sizeof(retrySeconds) / sizeof(retrySeconds[0]);
            schedule = st.autoStart && st.audioLoaded && !st.userPaused && !st.frozen &&
                st.config.playMode != MODE_SINGLE_LOOP && st.queue.size() > 1 &&
                !st.nextAudio.generation && st.playGen != prefetch.attempted;
        }
        std::function<void()> fn;
        {
            std::unique_lock<std::mutex> lk(st.qMu);
            const auto ready = [&] { return !st.running.load() || !st.tasks.empty(); };
            if (retry) st.qCv.wait_for(lk, std::chrono::seconds(retrySeconds[attempts]), ready);
            else if (schedule) st.qCv.wait_for(lk, prefetch.delay(st.playGen.load()), ready);
            else st.qCv.wait(lk, ready);
            if (!st.running.load()) {
                while (!st.tasks.empty()) st.tasks.pop();
                break;
            }
            if (!st.tasks.empty()) {
                fn = std::move(st.tasks.front());
                st.tasks.pop();
            }
        }
        if (fn) {
            try { fn(); } catch (...) {}
        } else if (retry) {
            uint64_t revision;
            std::string playlist;
            {
                std::lock_guard<std::mutex> lock(st.mu);
                if (!st.running || !st.autoStart || st.userPaused || st.frozen || retryGen != st.playGen ||
                    !st.retryStartup || !st.queue.empty() || st.playlistRequest != 1) continue;
                st.retryStartup = false;
                revision = st.authRevision;
                if (st.account.loggedIn) playlist = st.config.lastPlaylistId;
            }
            ++attempts;
            try {
                if (playlist.empty()) refreshAccount(revision, 1, true);
                else loadPlaylistSync(playlist, false, 1);
            } catch (...) { log("Startup retry failed"); }
        } else {
            try { prefetch.poll(st, clockMs()); }
            catch (...) { /* A failed optimization must not stop playback. */ }
        }
    }
    if (prefetch.job.valid()) prefetch.job.wait();
}

void RadioEngine::loadConfig() {
    auto& st = S();
    std::string txt = readTextFile(wideFromUtf8(st.dataDir + "config.ini"));
    Config c;
    std::istringstream iss(txt);
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq);
        std::string v = line.substr(eq + 1);
        auto trimS = [](std::string s) {
            size_t a = 0, b = s.size();
            while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
            while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) --b;
            return s.substr(a, b - a);
        };
        k = trimS(k);
        v = trimS(v);
        if (k == "play_mode") c.playMode = std::clamp(atoi(v.c_str()), 0, 2);
        else if (k == "quality") c.quality = std::clamp(atoi(v.c_str()), 0, 2);
        else if (k == "live_radio") c.liveRadio = (v != "0" && v != "false");
        else if (k == "owner") c.owner = _strtoi64(v.c_str(), nullptr, 10);
        else if (k == "first_track") c.firstTrack = _strtoi64(v.c_str(), nullptr, 10);
        else if (k == "station_language" && (v == "zh-CN" || v == "zh-TW" || v == "en")) c.stationLanguage = v;
        else if (k == "web_port") { int p = atoi(v.c_str()); if (p >= 1024 && p <= 65000) c.webPort = p; }
        else if (k == "last_playlist_id" && !v.empty()) c.lastPlaylistId = v;
    }
    std::lock_guard<std::mutex> lk(st.mu);
    st.config = c;
}

bool RadioEngine::saveConfig(const Config& c) {
    if (S().inGame) return false;
    std::ostringstream oss;
    oss << "[netease_radio]\r\n"
        << "play_mode=" << c.playMode << "\r\n"
        << "quality=" << c.quality << "\r\n"
        << "live_radio=" << (c.liveRadio ? 1 : 0) << "\r\n"
        << "station_language=" << c.stationLanguage << "\r\n"
        << "owner=" << c.owner << "\r\n"
        << "first_track=" << c.firstTrack << "\r\n"
        << "web_port=" << c.webPort << "\r\n"
        << "last_playlist_id=" << c.lastPlaylistId << "\r\n";
    return atomicWrite(wideFromUtf8(S().dataDir + "config.ini"), oss.str());
}

void RadioEngine::loadCookieFile() {
    auto& st = S();
    std::string ck = readTextFile(wideFromUtf8(st.dataDir + "cookie.txt"));
    while (!ck.empty() && (ck.back() == '\r' || ck.back() == '\n' || ck.back() == ' ')) ck.pop_back();
    if (!ck.empty()) {
        st.api.setCookie(ck);
        log("Saved session found; verification pending");
    }
}

void RadioEngine::setReception(bool audible, bool automatic, bool frozen, uint64_t inactiveMs) {
    auto& st = S();
    bool resume = false;
    if (frozen) audible = false;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        const bool becameAutomatic = audible && automatic && !st.autoStart;
        if (!becameAutomatic && st.audible == audible && st.frozen == frozen) {
            st.autoStart = audible && automatic;
            return;
        }
        const auto now = clockMs();
        capturePosition(st);
        settle(st, now);
        const bool wasFrozen = st.frozen;
        st.frozen = frozen;
        st.audible = audible;
        st.autoStart = audible && automatic;
        if (!audible) {
            // Cancel unfinished work, but retain the completed file for this queue.
            ++st.playGen;
            st.loading = false;
            if (st.useAudio) st.audio.setAudible(false);
            const auto awayAt = now > inactiveMs ? now - inactiveMs : 0;
            armClock(st, awayAt);
        } else {
            if (st.useAudio) st.audio.setAudible(true);
            resume = !st.userPaused && (automatic || (wasFrozen && st.started));
        }
    }
    if (resume) requestPlay(true);
}

void RadioEngine::setActiveWebPort(int port) {
    std::lock_guard<std::mutex> lk(S().mu);
    S().activeWebPort = port;
}

namespace {
void clearSession(EngineState& st) {
    ++st.playGen; ++st.playlistRequest; ++st.prefetchEpoch;
    if (st.useAudio) st.audio.stop();
    st.nextAudio = {}; st.queue.clear(); st.playlists.clear();
    st.currentIndex = -1; st.currentPlaylistId.clear(); st.currentPlaylistName.clear();
    st.loading = st.audioLoaded = st.started = st.userPaused = st.refillFM = false;
    st.offsetMs = st.leftAt = 0; st.account = {}; st.queueOwner = 0;
}
}

bool RadioEngine::qrCreate(std::string& key, std::string& url, std::string& err) {
    auto& st = S();
    uint64_t revision;
    {
        std::lock_guard<std::mutex> lock(st.mu);
        if (st.inGame || !st.running || st.authState == "checking") {
            err = "正在验证原有登录，请稍后再试"; return false;
        }
        revision = ++st.authRevision;
        st.qrKey.clear();
    }
    NetEaseApi login;
    if (!login.qrCreateKey(key, err)) return false;
    std::lock_guard<std::mutex> lock(st.mu);
    if (st.authRevision != revision || !st.running) return false;
    st.qrKey = key;
    url = "https://music.163.com/login?codekey=" + key;
    return true;
}

QrCheckResult RadioEngine::qrCheck(const std::string& key) {
    auto& st = S();
    uint64_t revision;
    {
        std::lock_guard<std::mutex> lock(st.mu);
        if (st.inGame || key.empty() || key != st.qrKey) return {800, "二维码已失效"};
        revision = st.authRevision;
    }
    // Validate a new session in isolation. A failed scan must not replace a working login.
    NetEaseApi login;
    std::vector<std::string> headers;
    auto result = login.qrCheck(key, headers);
    if (result.code != 803) return result;
    const auto cookie = login.getCookie();
    if (headers.empty() || cookie.empty()) return {-1, "未收到登录凭据，请重新扫码"};
    auto account = login.getAccount();
    if (!account.loggedIn) return {-1, account.unavailable ? "无法验证账号，请检查网络" : "未通过账号验证，请重新扫码"};
    auto lists = buildBuiltinPlaylists(true, login.getUserPlaylists(account.uid));
    uint64_t request;
    std::string target;
    {
        std::lock_guard<std::mutex> lock(st.mu);
        if (!st.running || revision != st.authRevision || st.qrKey != key) return {800, "登录请求已过期"};
        if (!atomicWrite(wideFromUtf8(st.dataDir + "cookie.txt"), cookie)) {
            st.statusHint = "无法保存登录，请检查数据目录的写权限";
            if (!st.account.loggedIn) st.authState = "storage_error";
            return {-1, st.statusHint};
        }
        ++st.authRevision; st.qrKey.clear();
        clearSession(st);
        st.api.setCookie(cookie); st.account = account; st.playlists = std::move(lists);
        st.authState = "ready"; st.statusHint = "账号已验证，登录已保存";
        if (st.config.owner && st.config.owner != account.uid) {
            st.statusHint = "账号已切换，请重新选择歌单";
            return result;
        }
        target = st.config.lastPlaylistId;
        request = st.playlistRequest;
    }
    postTask([this,target,request]{loadPlaylistSync(target,false,request);});
    return result;
}

bool RadioEngine::logout() {
    auto& st = S();
    std::lock_guard<std::mutex> lock(st.mu);
    if (st.inGame) return false;
    ++st.authRevision; st.qrKey.clear();
    if (!DeleteFileW(wideFromUtf8(st.dataDir + "cookie.txt").c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND) {
        st.statusHint = "无法清除本地登录文件"; return false;
    }
    st.api.setCookie(""); clearSession(st);
    st.authState = "missing"; st.statusHint = "已退出登录";
    return true;
}

void RadioEngine::refreshAccountAsync() {
    auto& st = S();
    std::lock_guard<std::mutex> lock(st.mu);
    if (st.inGame || st.authState == "checking") return;
    const auto revision = ++st.authRevision;
    const auto request = ++st.playlistRequest;
    st.qrKey.clear(); st.authState = "checking"; st.loading = false;
    postTask([this,revision,request] {refreshAccount(revision,request,false);});
}

void RadioEngine::refreshAccount(uint64_t revision, uint64_t request, bool initial) {
    auto& st = S();
    const bool missing = st.api.getCookie().empty();
    const auto acc = missing ? AccountInfo{} : st.api.getAccount();
    std::vector<Playlist> lists;
    if (acc.loggedIn && !st.inGame) lists = buildBuiltinPlaylists(true, st.api.getUserPlaylists(acc.uid));
    std::string target;
    {
        std::lock_guard<std::mutex> lock(st.mu);
        if (!st.running || st.authRevision != revision) return;
        if (!acc.loggedIn) {
            // Preserve request 1 and its play intent on a temporary startup failure.
            st.retryStartup = st.inGame && initial && request == 1 && !missing && acc.unavailable;
            if (!st.retryStartup) clearSession(st);
            st.authState = missing ? "missing" : acc.unavailable ? "offline" : "invalid";
            st.statusHint = missing ? "请先在桌面控制台扫码登录" : acc.unavailable ? "账号验证暂不可用，原登录文件未更改" : "登录已失效，请重新扫码";
            log("Account: " + st.authState);
            return;
        }
        st.account = acc; st.playlists = std::move(lists); st.authState = "ready";
        log("Account verified");
        st.statusHint = "登录有效";
        if (!initial && !st.queue.empty()) return;
        if (st.config.owner && st.config.owner != acc.uid) {
            st.statusHint = "登录账号已变更，请在桌面端重新选择歌单";
            return;
        }
        target = st.config.lastPlaylistId;
    }
    loadPlaylistSync(target, false, request);
}

std::vector<Playlist> RadioEngine::getPlaylists() {
    std::lock_guard<std::mutex> lk(S().mu);
    return S().playlists;
}

std::vector<Track> RadioEngine::getQueue() {
    std::lock_guard<std::mutex> lk(S().mu);
    return S().queue;
}

void RadioEngine::loadPlaylistAsync(const std::string& playlistId, bool autoPlay) {
    auto& st = S();
    uint64_t request;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        if (!st.account.loggedIn) return;
        request = ++st.playlistRequest;
        st.loading = true;
        ++st.playGen;
    }
    postTask([this, playlistId, autoPlay, request]() {
        loadPlaylistSync(playlistId, autoPlay, request);
    });
}

void RadioEngine::loadPlaylistSync(const std::string& playlistId, bool autoPlay, uint64_t request) {
    auto& st = S();
    {
        std::lock_guard<std::mutex> lk(st.mu);
        if (!request) request = ++st.playlistRequest;
        if (st.playlistRequest != request || !st.running) return;
        st.loading = true;
        st.statusHint = "正在加载歌单...";
    }

    std::vector<Track> tracks;
    std::string plName;
    std::string err;
    bool ok = false;

    if (playlistId == "daily") {
        plName = "每日推荐歌曲";
        ok = st.api.getDailyRecommend(tracks, err);
    } else if (playlistId == "fm") {
        plName = "私人 FM";
        ok = st.api.getPersonalFM(tracks, err);
    } else {
        ok = st.api.getPlaylistTracks(playlistId, plName, tracks, err);
    }
    if (ok && !err.empty()) {
        log("loadPlaylist partial (" + playlistId + "): " + err);
    }

    if (!ok || tracks.empty()) {
        std::lock_guard<std::mutex> lk(st.mu);
        if (request != st.playlistRequest) return;
        st.loading = false;
        if (ok && tracks.empty() && !st.inGame) {
            st.statusHint = "歌单为空，已保留原选择";
            return;
        }
        if (ok && tracks.empty()) {
            if (st.useAudio) st.audio.stop();
            ++st.playGen;
            st.queue.clear();
            st.currentIndex = -1;
            st.offsetMs = st.leftAt = 0;
            st.started = st.audioLoaded = st.refillFM = false;
            st.currentPlaylistId = playlistId;
            st.currentPlaylistName = plName;
            st.statusHint = "歌单为空，请选择其他歌单";
            return;
        }
        st.retryStartup = st.inGame && request == 1 && st.queue.empty();
        st.statusHint = err.empty() ? "加载失败，保留原歌单" : err;
        log("loadPlaylist failed (" + playlistId + "): " + st.statusHint);
        return;
    }

    uint64_t generation;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        if (!st.running || request != st.playlistRequest) return;
        if (!st.inGame && request != 1 && (playlistId != st.config.lastPlaylistId || !st.config.owner)) {
            auto next = st.config; next.lastPlaylistId = playlistId;
            next.owner = st.account.uid; next.firstTrack = 0;
            if (!saveConfig(next)) { st.loading = false; st.statusHint = "保存歌单失败"; return; }
            st.config = next;
        }
        const bool pausedDuringLoad = st.lastPause == request;
        generation = ++st.playGen;
        st.nextAudio = {};
        if (st.useAudio) st.audio.pause();
        st.queue = std::move(tracks);
        st.queueOwner = st.account.uid;
        st.currentPlaylistId = playlistId;
        st.currentPlaylistName = plName;
        // Pick the cursor once, not on every tune or save-game reload.
        const bool initialGameQueue = st.inGame && request == 1;
        Cursor start{0,0};
        bool pinned = false;
        if (st.config.firstTrack > 0 && st.config.lastPlaylistId == playlistId && playlistId != "fm") {
            const auto picked = std::find_if(st.queue.begin(), st.queue.end(), [&](const Track& t) {
                return t.id == st.config.firstTrack;
            });
            pinned = picked != st.queue.end();
            if (pinned) start = {int(picked - st.queue.begin()), 0};
        }
        if (!pinned && initialGameQueue && playlistId != "fm") start = randomLaunch(st.queue, st.rng);
        selectTrack(st, start.index);
        st.offsetMs = start.offset;
        if (st.config.playMode == MODE_SHUFFLE) st.order.reset(int(st.queue.size()), start.index, st.rng());
        else st.order = {};
        st.config.lastPlaylistId = playlistId;
        if (request == 1 || !st.inGame) {
            autoPlay = st.autoStart && !st.userPaused;
        }
        if (pausedDuringLoad) { st.userPaused = true; autoPlay = false; }
        st.started = autoPlay;
        if (!autoPlay) st.leftAt = 0;
        st.loading = autoPlay && st.audible;
        st.statusHint = (st.inGame ? "已加载：" : "已选歌单：") + plName + "（" + std::to_string(st.queue.size()) + " 首）";
    }
    log("Playlist loaded");
    if (autoPlay) startTrackSync(generation);
}

bool RadioEngine::playTrackAt(int index) {
    auto& st = S();
    uint64_t gen;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        if (index < 0 || index >= int(st.queue.size()) || !st.account.loggedIn || (!st.inGame && st.loading)) return false;
        if (!st.inGame) {
            Config next = st.config;
            next.owner = st.account.uid; next.firstTrack = st.queue[index].id;
            if (st.currentPlaylistId == "fm") return false;
            next.lastPlaylistId = st.currentPlaylistId;
            if (!saveConfig(next)) return false;
            st.config = next; st.currentIndex = index;
            st.statusHint = "已保存起始曲目"; return true;
        }
        ++st.playlistRequest;
        gen = ++st.playGen;
        if (st.useAudio) st.audio.pause();
        selectTrack(st, index);
        st.order.reset(int(st.queue.size()), index, st.rng());
    }
    postTask([this, gen]() { startTrackSync(gen); });
    return true;
}

bool RadioEngine::clearFirstTrack() {
    auto& st = S();
    std::lock_guard<std::mutex> lk(st.mu);
    if (st.inGame || st.loading || !st.account.loggedIn || st.currentPlaylistId.empty()) return false;
    auto next = st.config;
    next.firstTrack = 0;
    if (!saveConfig(next)) return false;
    st.config = next;
    st.statusHint = "下次启动时将随机选择播出时间点";
    return true;
}

bool RadioEngine::playSingleTrack(const Track& t) {
    if (t.id <= 0) return false;
    auto& st = S();
    std::lock_guard<std::mutex> lock(st.mu);
    if (!st.account.loggedIn || st.inGame) return false;
    Config next = st.config;
    next.owner = st.account.uid; next.firstTrack = t.id;
    next.lastPlaylistId = "song:" + std::to_string(t.id);
    if (!saveConfig(next)) return false;
    ++st.playlistRequest; st.loading = false;
    st.currentPlaylistId = next.lastPlaylistId; st.currentPlaylistName = "搜索选曲";
    st.config = next; st.queue = { t }; st.currentIndex = 0; st.queueOwner = st.account.uid;
    st.statusHint = "已保存搜索选曲"; return true;
}

std::vector<Track> RadioEngine::searchSongs(const std::string& query, std::string& outErr) {
    std::vector<Track> tracks;
    S().api.searchSongs(query, tracks, outErr);
    return tracks;
}

void RadioEngine::startTrackSync(uint64_t gen, int hopCount) {
    auto& st = S();
    Track track;
    int quality;
    NextAudio prepared;
    const auto preparationStart = std::chrono::steady_clock::now();
    std::atomic<bool> cancelLogged{false};
    const auto cancelled = [&] {
        const bool value = !st.running || st.playGen != gen;
        if (value && !cancelLogged.exchange(true)) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - preparationStart).count();
            log("Audio preparation superseded after " + std::to_string(elapsed) + " ms");
        }
        return value;
    };
    {
        std::lock_guard<std::mutex> lk(st.mu);
        if (!st.running || gen != st.playGen || !st.audible || st.userPaused || st.currentIndex < 0) return;
        st.mediaGen = 0;
        track = st.queue[st.currentIndex];
        quality = st.config.quality;
        if (st.nextAudio.generation && st.nextAudio.song == track.id && st.nextAudio.quality == quality &&
            st.nextAudio.owner == st.queueOwner && st.account.uid == st.queueOwner)
            prepared = std::move(st.nextAudio);
        st.nextAudio = {};
        st.started = true;
        st.loading = true;
        st.apiDurMs = track.durationMs;
        st.statusHint = "正在缓冲：" + track.title;
    }

    auto failed = [&](const std::string& reason) {
        uint64_t next;
        {
            std::lock_guard<std::mutex> lk(st.mu);
            if (gen != st.playGen) return;
            const int count = int(st.queue.size());
            const int target = hopCount < (std::min)(5, count - 1)
                ? st.order.step(st.currentIndex, count, st.config.playMode, st.currentPlaylistId == "fm") : -1;
            if (target < 0) {
                st.statusHint = reason;
                st.loading = false;
                st.started = false;
                return;
            }
            selectTrack(st, target);
            next = ++st.playGen;
        }
        startTrackSync(next, hopCount + 1);
    };

    const auto stem = st.cacheDirW + L"cur_" + std::to_wstring(1 - st.audioSlot);
    std::wstring localAudio;
    int64_t urlDurMs = 0;
    if (prepared.generation) {
        const auto path = stem + extension(prepared.type);
        if (MoveFileExW((st.cacheDirW + L"cur_next.tmp").c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            localAudio = path;
            urlDurMs = prepared.duration;
        }
    }
    const auto sourceStart = clockMs();
    uint64_t urlReady = sourceStart;
    const bool fetched = localAudio.empty();
    if (fetched) {
        std::string audioUrl, audioType, err;
        if (!st.api.getSongUrl(track.id, quality, audioUrl, urlDurMs, audioType, err, cancelled)) {
            failed(err);
            return;
        }
        if (cancelled()) return;
        urlReady = clockMs();
        localAudio = stem + extension(audioType);
        if (!st.api.downloadToFile(audioUrl, localAudio, 80u << 20, cancelled)) {
            failed("音频下载失败，请检查网络");
            return;
        }
    }

    bool loaded;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        if (gen != st.playGen || !st.audible || st.userPaused) return;
        if (urlDurMs > 0) {
            st.apiDurMs = urlDurMs;
            st.queue[st.currentIndex].durationMs = urlDurMs;
        }
        if (st.apiDurMs > 0 && st.offsetMs >= st.apiDurMs) st.offsetMs = 0;
        loaded = !st.useAudio || st.audio.loadAndPlay(localAudio, true, st.offsetMs, gen);
        st.loading = false;
        if (loaded) st.audioSlot = 1 - st.audioSlot;
        st.audioLoaded = loaded;
        st.seekOnResume = false;
        st.mediaGen = loaded ? gen : 0;
        if (loaded) st.statusHint = "正在播放";
    }
    if (!loaded) { failed("本地音频解码器加载失败"); return; }
    // Record slow transfers only, after handing the file to the decoder.
    const auto ready = clockMs();
    if (fetched && ready - sourceStart >= 250) {
        log("Audio wait: url=" + std::to_string(urlReady - sourceStart) +
            "ms download+submit=" + std::to_string(ready - urlReady) + "ms");
    }
}

void RadioEngine::play() {
    requestPlay(false);
}

void RadioEngine::requestPlay(bool automatic) {
    const auto generation = S().playGen.load();
    postTask([this, automatic, generation]() {
        auto& st = S();
        bool needFM;
        {
            std::lock_guard<std::mutex> lk(st.mu);
            if (!st.audible || generation != st.playGen || (automatic && st.userPaused)) return;
            needFM = st.refillFM;
            st.userPaused = false;
            if (st.queue.empty()) {
                st.statusHint = "播放列表为空，请先选择歌单";
                return;
            }
#ifdef NER_PCM_SOURCE
            if (st.audioLoaded && st.audio.decodeFailed()) st.audioLoaded = false;
#endif
            if (st.audioLoaded && st.useAudio) {
                if (st.audio.isPlaying()) return;
                // A paused decoder already has the right position. An unnecessary
                // FLAC seek can land on a different frame after playback resumes.
                if (st.seekOnResume && !st.audio.seek(st.offsetMs)) log("Live radio: seek unavailable");
                st.seekOnResume = false;
                st.audio.play();
                st.started = true;
                st.statusHint = "正在播放";
                return;
            }
        }
        if (needFM) loadPlaylistSync("fm", true);
        else startTrackSync(generation);
    });
}

void RadioEngine::pause() {
    auto& st = S();
    std::lock_guard<std::mutex> lk(st.mu);
    capturePosition(st);
    settle(st, clockMs());
    ++st.playGen;
    st.userPaused = true;
    st.nextAudio = {};
    st.lastPause = st.playlistRequest;
    st.loading = false;
    if (st.useAudio) st.audio.pause();
    st.statusHint = "已暂停";
}

void RadioEngine::togglePlayPause() {
    auto& st = S();
    bool shouldPause;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        shouldPause = !st.userPaused && (st.loading || (st.useAudio && st.audio.isPlaying()));
    }
    if (shouldPause) pause();
    else play();
}

void RadioEngine::next(bool fromAutoEnd) {
    const auto item = S().mediaGen.load();
    if (!fromAutoEnd || item) stepTrack(1, fromAutoEnd ? item : 0);
}

void RadioEngine::prev() { stepTrack(-1); }

void RadioEngine::stepTrack(int direction, uint64_t endedGeneration) {
    auto& st = S();
    uint64_t gen;
    bool refill;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        if (endedGeneration && (st.mediaGen != endedGeneration || !st.audioLoaded ||
            st.userPaused || !st.audible)) return;
        const int count = int(st.queue.size());
        if (!count) { st.statusHint = "播放列表为空，请先选择歌单"; return; }
        settle(st, clockMs());
        if (st.config.playMode == MODE_SHUFFLE && st.audioLoaded &&
            (endedGeneration || st.audio.isPlaying())) st.order.remember();
        const bool repeat = endedGeneration && st.config.playMode == MODE_SINGLE_LOOP;
        if (endedGeneration && (repeat || (count == 1 && st.currentPlaylistId != "fm")) &&
            st.useAudio && st.audio.getPositionMs() > 0 && st.audio.seek(0)) {
            st.offsetMs = 0;
            st.seekOnResume = false;
            st.audio.play();
            return;
        }
        int index = repeat ? st.currentIndex : st.order.navigate(st.currentIndex, count,
            st.config.playMode, st.currentPlaylistId == "fm", direction);
        ++st.playlistRequest;
        gen = ++st.playGen;
        if (st.useAudio) st.audio.pause();
        refill = index < 0;
        if (!refill) selectTrack(st, index);
        else { st.refillFM = true; st.audioLoaded = false; }
    }
    postTask([this, gen, refill, endedGeneration]() {
        auto& st = S();
        // Advance the cursor for every keypress but buffer only the final destination.
        if (!endedGeneration) {
            std::unique_lock<std::mutex> lk(st.qMu);
            if (st.qCv.wait_for(lk, std::chrono::milliseconds(100), [&] {
                return st.playGen != gen || !st.running;
            })) return;
        }
        if (st.playGen != gen) return;
        if (refill) loadPlaylistSync("fm", true);
        else startTrackSync(gen);
    });
}

Config RadioEngine::getConfig() {
    std::lock_guard<std::mutex> lk(S().mu);
    return S().config;
}

bool RadioEngine::updateConfig(const Config& cfg) {
    auto& st = S();
    Config saved = cfg;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        saved.lastPlaylistId = st.config.lastPlaylistId;
        saved.owner = st.config.owner;
        saved.firstTrack = st.config.firstTrack;
        saved.playMode = std::clamp(saved.playMode, 0, 2);
        if (!st.inGame && !saveConfig(saved)) return false;
        const auto now = clockMs();
        settle(st, now);
        if (saved.playMode == MODE_SHUFFLE && st.config.playMode != MODE_SHUFFLE)
            st.order.reset(static_cast<int>(st.queue.size()), st.currentIndex, st.rng());
        if (saved.quality != st.config.quality || saved.playMode != st.config.playMode) {
            ++st.prefetchEpoch;
            st.nextAudio = {};
        }
        st.config = saved;
        armClock(st, now);
    }
    return true;
}

void RadioEngine::setPlayMode(int mode) {
    Config c = getConfig();
    c.playMode = std::max(0, std::min(2, mode));
    updateConfig(c);
}

// Wheel metadata does not need the Web snapshot, account, config or decoder position.
bool RadioEngine::nowPlaying(std::string& title, std::string& artist) {
    auto& st = S();
    std::lock_guard<std::mutex> lock(st.mu);
    if (!st.audible || !st.audioLoaded || st.seekOnResume || st.currentIndex < 0 || !st.audio.isPlaying()) return false;
    const auto& t = st.queue[st.currentIndex];
    title = t.title; artist = t.artist;
    return true;
}

Snapshot RadioEngine::getSnapshot() {
    auto& st = S();
    Snapshot out;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        out.loading = st.loading;
        out.posMs = st.offsetMs;
        out.currentIndex = st.currentIndex;
        out.queueSize = static_cast<int>(st.queue.size());
        if (st.currentIndex >= 0 && st.currentIndex < out.queueSize) {
            out.hasTrack = true;
            out.currentTrack = st.queue[static_cast<size_t>(st.currentIndex)];
        }
        out.currentPlaylistId = st.currentPlaylistId;
        out.currentPlaylistName = st.currentPlaylistName;
        out.statusHint = st.statusHint;
        out.account = st.account;
        out.authState = st.authState;
        out.config = st.config;
        out.activeWebPort = st.activeWebPort;
        out.durMs = out.hasTrack ? out.currentTrack.durationMs : 0;
        if (st.useAudio && st.audioLoaded && st.audible && !st.seekOnResume) {
#ifdef NER_PCM_SOURCE
            if (st.audio.decodeFailed()) out.statusHint = "音频解码失败，请重试或切歌";
#endif
            out.playing = st.audio.isPlaying();
            out.paused = st.audio.isPaused();
            out.posMs = st.audio.getPositionMs();
            const int64_t duration = st.audio.getDurationMs();
            if (duration > 0) out.durMs = duration;
        } else out.paused = st.userPaused || st.started;
    }
    out.stampMs = GetTickCount64();
    return out;
}

uint32_t RadioEngine::readPcm(float* output, uint32_t frames) {
    return S().audio.readPcm(output, frames);
}

}  // namespace radio
