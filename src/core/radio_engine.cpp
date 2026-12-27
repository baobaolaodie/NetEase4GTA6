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

struct NextAudio {
    uint64_t generation = 0;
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
    bool audible = true;  // Desktop console is not controlled by a vehicle.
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
    bool (*freezeQuery)() = nullptr;
    std::thread monitor;
    std::string resumeData;
    std::string artPath;
    std::string bgPath;
    std::string statusHint = "正在初始化...";
    int activeWebPort = 16380;
    bool inCar = false;
    std::string gameRadioText = "步行中";

    RadioEngine::ToastFn toastFn = nullptr;
    int audioSlot = 0;
    NextAudio nextAudio;
    std::atomic<uint64_t> prefetchEpoch{0};
    std::map<int64_t, std::pair<std::string, std::string>> artCache;  // songId -> (cover, bg)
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
    if (!st.audible && !st.frozen && st.started && !st.userPaused && st.config.enabled &&
        st.config.triggerMode == TRIG_NATIVE && st.config.liveRadio && !st.refillFM) st.leftAt = now;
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

// Store a cursor only, never a timestamp: time outside the process must not count.
// IDs are private local state. Keep the shuffle seed only for an identical queue.
void checkpoint(EngineState& st) {
    std::string value;
    {
        std::lock_guard<std::mutex> guard(st.mu);
        if (!st.started || st.currentIndex < 0 || st.queueOwner != st.account.uid ||
            st.currentPlaylistId.empty() || st.currentPlaylistId == "fm") return;
        const auto now = clockMs();
        capturePosition(st);
        settle(st, now);
        armClock(st, now);
        std::ostringstream out;
        out << "NER1 " << st.queueOwner << " " << st.currentPlaylistId << " " << st.currentIndex
            << " " << st.queue[st.currentIndex].id << " " << st.offsetMs << " " << st.userPaused;
        if (st.config.playMode == MODE_SHUFFLE) {
            out << " " << st.order.seed << " " << st.order.first << " " << st.order.round << " " << st.order.pos;
            for (const auto& t : st.queue) out << " " << t.id;
            out << " " << st.order.heard.size();
            for (auto key : st.order.heard) out << " " << key;
        }
        value = out.str();
        if (value == st.resumeData) return;
    }
    const auto path = wideFromUtf8(st.dataDir + "playback.state");
    const auto temp = path + L".tmp";
    if (writeTextFile(temp, value) && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        std::lock_guard<std::mutex> lk(st.mu);
        st.resumeData = value;
    }
}

void restore(EngineState& st) {
    std::istringstream in(st.resumeData);
    std::string tag, playlist;
    int64_t uid, song, offset;
    bool paused;
    int index;
    if (!(in >> tag >> uid >> playlist >> index >> song >> offset >> paused) || tag != "NER1" ||
        uid != st.queueOwner || playlist != st.currentPlaylistId || playlist == "fm" || offset < 0) return;
    const int n = static_cast<int>(st.queue.size());
    if (index < 0 || index >= n || st.queue[index].id != song) {
        index = 0;
        while (index < n && st.queue[index].id != song) ++index;
        if (index == n) return;
    }
    const auto length = st.queue[index].durationMs;
    st.currentIndex = index;
    st.apiDurMs = length;
    st.offsetMs = offset < length ? offset : 0;
    st.userPaused = paused;
    st.order.reset(n, index, st.rng());
    PlayOrder saved;
    if (st.config.playMode != MODE_SHUFFLE || !(in >> saved.seed >> saved.first >> saved.round >> saved.pos) ||
        saved.first < 0 || saved.first >= n || saved.pos < 0 || saved.pos >= n) return;
    for (const auto& t : st.queue) {
        int64_t id;
        if (!(in >> id) || id != t.id) return;
    }
    int historyCount;
    if (!(in >> historyCount) || historyCount < 0 || historyCount > 128) return;
    for (int i = 0; i < historyCount; ++i) {
        uint64_t key;
        if (!(in >> key) || (!saved.heard.empty() && key <= saved.heard.back())) return;
        saved.heard.push_back(key);
    }
    std::string extra;
    if (in >> extra) return;
    saved.deal(n);
    if (saved.slots[saved.pos] == index) st.order = std::move(saved);
}

EngineState& S() {
#if defined(NER_VICEHOOK_ASI) || defined(NER_GAME_HOST)
    // Process teardown may bypass stop(). Never destroy joinable threads under the
    // Windows loader lock. Explicit stop before a live unload is still required.
    struct Owner {
        EngineState* state = new EngineState;
        ~Owner() {
            if (!state->running && !state->worker.joinable() && !state->monitor.joinable()) delete state;
        }
    };
    static Owner owner;
    return *owner.state;
#else
    static EngineState s;
    return s;
#endif
}

// The monitor owns this job. Keep speculative I/O off both the monitor and the
// foreground worker so a slow CDN cannot delay a pause or a manual skip.
struct Prefetch {
    std::future<void> job;
    uint64_t attempted = 0;
    uint64_t observed = 0;
    uint64_t checkAt = 0;

    void poll(EngineState& st, uint64_t now) {
        const uint64_t gen = st.playGen;
        if (gen == attempted || now < checkAt) return;
        checkAt = now + 250;
        if (job.valid() && job.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) return;
        NextAudio next;
        uint64_t epoch;
        {
            std::lock_guard<std::mutex> lk(st.mu);
            if (!st.running || gen != st.playGen || !st.autoStart || !st.config.enabled ||
                st.config.triggerMode != TRIG_NATIVE || st.config.playMode == MODE_SINGLE_LOOP ||
                !st.audioLoaded || st.loading || st.frozen || st.userPaused || st.seekOnResume ||
                st.queue.size() < 2 || st.queueOwner != st.account.uid || !st.audio.isPlaying()) return;
            if (observed != gen) { observed = gen; checkAt = now + 500; return; }
            const auto duration = st.audio.getDurationMs();
            const auto remaining = duration - st.audio.getPositionMs();
            if (remaining <= 0 || remaining > (std::min)(int64_t(12000), duration / 3)) return;
            attempted = gen;
            auto preview = st.order; // Never mutate the real shuffle bag or listening history.
            const int idx = preview.navigate(st.currentIndex, int(st.queue.size()), st.config.playMode,
                                             st.currentPlaylistId == "fm", 1);
            if (idx < 0) return;
            next.generation = gen;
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

void RadioEngine::setToastCallback(ToastFn fn) {
    std::lock_guard<std::mutex> lk(S().mu);
    S().toastFn = fn;
}

void RadioEngine::notify(const std::string& utf8) {
    ToastFn fn = nullptr;
    {
        std::lock_guard<std::mutex> lk(S().mu);
        fn = S().toastFn;
    }
    if (fn) fn(utf8.c_str());
}

std::string RadioEngine::dataDir() const {
    std::lock_guard<std::mutex> lk(S().mu);
    return S().dataDir;
}

std::string RadioEngine::cacheDir() const {
    std::lock_guard<std::mutex> lk(S().mu);
    return S().cacheDir;
}

void RadioEngine::setFreezeQuery(bool (*query)()) { S().freezeQuery = query; }

void RadioEngine::start(const std::string& dataDirIn, bool startAudio, bool inGame) {
    auto& st = S();
    if (st.running.exchange(true)) return;

    {
        std::lock_guard<std::mutex> lk(st.mu);
        st.dataDir = normalizeDir(dataDirIn);
        st.cacheDir = st.dataDir + "cache\\";
        st.cacheDirW = wideFromUtf8(st.cacheDir);
        st.useAudio = startAudio;
        st.audible = !inGame;
        st.autoStart = false;
        st.nextAudio = {};
        st.started = st.frozen = st.refillFM = st.audioLoaded = st.loading = false;
        st.queue.clear();
        st.currentIndex = -1;
        st.playlistRequest = 0;
        st.offsetMs = 0;
        st.userPaused = false;
        st.leftAt = 0;
        ensureDirTree(wideFromUtf8(st.dataDir));
        ensureDirTree(st.cacheDirW);
        // Clean stale audio/art temp files from previous session
        WIN32_FIND_DATAW fd{};
        HANDLE hf = FindFirstFileW((st.cacheDirW + L"art-*").c_str(), &fd);
        if (hf != INVALID_HANDLE_VALUE) {
            do { DeleteFileW((st.cacheDirW + fd.cFileName).c_str()); } while (FindNextFileW(hf, &fd));
            FindClose(hf);
        }
        hf = FindFirstFileW((st.cacheDirW + L"cur_*").c_str(), &fd);
        if (hf != INVALID_HANDLE_VALUE) {
            do { DeleteFileW((st.cacheDirW + fd.cFileName).c_str()); } while (FindNextFileW(hf, &fd));
            FindClose(hf);
        }
    }

    loadConfig();
    st.resumeData = readTextFile(wideFromUtf8(st.dataDir + "playback.state"));
    loadCookieFile();
    log("NetEaseRadio Standalone engine started. dataDir=" + st.dataDir);

    if (startAudio) {
        st.audio.init(st.cacheDirW, [this](uint64_t item) {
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
        });
        st.audio.setVolume(getConfig().volume);
        st.audio.setAudible(!inGame);
    }

    st.playlistRequest = 1;
    st.worker = std::thread([this]() { this->workerLoop(); });

    // Script fibers stop ticking inside the pause menu. Never wait for HTTP to mute.
    st.monitor = std::thread([this]() {
        auto& state = S();
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        Prefetch prefetch;
        auto savedAt = clockMs();
        while (state.running) {
            std::unique_lock<std::mutex> lock(state.qMu);
            if (state.qCv.wait_for(lock, std::chrono::milliseconds(100), [&] { return !state.running; })) break;
            lock.unlock();
            if (state.freezeQuery && state.freezeQuery()) setReception(false, false, true);
            const auto now = clockMs();
            try { prefetch.poll(state, now); }
            catch (...) { /* Speculation is optional even under resource pressure. */ }
            if (now - savedAt >= 5000) {
                checkpoint(state);
                savedAt = now;
            }
        }
        if (prefetch.job.valid()) prefetch.job.wait();
        if (SUCCEEDED(com)) CoUninitialize();
    });

    // Initial account & playlist bootstrap
    postTask([this]() {
        this->refreshAccountLocked();
        Config cfg = this->getConfig();
        std::string targetPl = cfg.lastPlaylistId;
        bool loggedIn = false;
        {
            std::lock_guard<std::mutex> lk(S().mu);
            loggedIn = S().account.loggedIn;
        }
        if (targetPl.empty() || (!loggedIn && (targetPl == "daily" || targetPl == "fm"))) {
            targetPl = loggedIn ? "daily" : "3778678";
        }
        loadPlaylistSync(targetPl, false, 1);
    });
}

void RadioEngine::stop() {
    auto& st = S();
    if (!st.running.exchange(false)) return;
    st.playGen.fetch_add(1);
    st.qCv.notify_all();
    if (st.monitor.joinable()) st.monitor.join();
    if (st.worker.joinable()) st.worker.join();
    checkpoint(st);
    if (st.useAudio) st.audio.shutdown();
    log("NetEaseRadio engine stopped.");
}

void RadioEngine::workerLoop() {
    auto& st = S();
    while (true) {
        std::function<void()> fn;
        {
            std::unique_lock<std::mutex> lk(st.qMu);
            st.qCv.wait(lk, [&]() { return !st.running.load() || !st.tasks.empty(); });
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
        }
    }
}

void RadioEngine::loadConfig() {
    auto& st = S();
    std::string txt = readTextFile(wideFromUtf8(st.dataDir + "config.ini"));
    Config c;
#ifdef NER_GAME_HOST
    c.cardMode = CARD_OFF; // The native wheel already shows both metadata fields.
#endif
    bool hasRadioSettings = false;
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
        if (k == "enabled") c.enabled = (v != "0" && v != "false");
        else if (k == "trigger_mode") c.triggerMode = std::max(0, std::min(3, atoi(v.c_str())));
        else if (k == "play_mode") c.playMode = std::max(0, std::min(2, atoi(v.c_str())));
        else if (k == "quality") c.quality = std::max(0, std::min(2, atoi(v.c_str())));
        else if (k == "volume") c.volume = std::max(0, std::min(100, atoi(v.c_str())));
        else if (k == "pause_on_exit") c.pauseOnExit = (v != "0" && v != "false");
        else if (k == "vehicle_volume") c.vehicleVolume = (v == "1" || v == "true");
        else if (k == "wheel_track") c.wheelTrack = (v == "1" || v == "true");
        else if (k == "live_radio") {
            hasRadioSettings = true;
            c.liveRadio = (v != "0" && v != "false");
        }
        else if (k == "pad_mode") c.padMode = std::max(0, std::min(2, atoi(v.c_str())));
        else if (k == "card_mode") c.cardMode = std::max(0, std::min(2, atoi(v.c_str())));
        else if (k == "card_pos") c.cardPos = std::max(0, std::min(5, atoi(v.c_str())));
        else if (k == "card_nudge_x") c.cardNudgeX = std::max(-50, std::min(50, atoi(v.c_str())));
        else if (k == "card_nudge_y") c.cardNudgeY = std::max(-50, std::min(50, atoi(v.c_str())));
        else if (k == "card_size") c.cardSize = std::max(50, std::min(200, atoi(v.c_str())));
        else if (k == "web_port") { int p = atoi(v.c_str()); if (p >= 1024 && p <= 65000) c.webPort = p; }
        else if (k == "last_playlist_id" && !v.empty()) c.lastPlaylistId = v;
    }
#ifdef NER_GAME_HOST
    c.triggerMode = TRIG_NATIVE;
#endif
    // Old installations defaulted to playing while the receiver was off.
    if (!hasRadioSettings && c.triggerMode == TRIG_RADIO_OFF) c.triggerMode = TRIG_NATIVE;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        st.config = c;
    }
    if (txt.empty()) saveConfig(c);
}

void RadioEngine::saveConfig(const Config& c) {
    std::ostringstream oss;
    oss << "[netease_radio]\r\n"
        << "enabled=" << (c.enabled ? 1 : 0) << "\r\n"
        << "trigger_mode=" << c.triggerMode << "\r\n"
        << "play_mode=" << c.playMode << "\r\n"
        << "quality=" << c.quality << "\r\n"
        << "volume=" << c.volume << "\r\n"
        << "pause_on_exit=" << (c.pauseOnExit ? 1 : 0) << "\r\n"
        << "live_radio=" << (c.liveRadio ? 1 : 0) << "\r\n"
        << "vehicle_volume=" << (c.vehicleVolume ? 1 : 0) << "\r\n"
        << "wheel_track=" << (c.wheelTrack ? 1 : 0) << "\r\n"
        << "pad_mode=" << c.padMode << "\r\n"
        << "card_mode=" << c.cardMode << "\r\n"
        << "card_pos=" << c.cardPos << "\r\n"
        << "card_nudge_x=" << c.cardNudgeX << "\r\n"
        << "card_nudge_y=" << c.cardNudgeY << "\r\n"
        << "card_size=" << c.cardSize << "\r\n"
        << "web_port=" << c.webPort << "\r\n"
        << "last_playlist_id=" << c.lastPlaylistId << "\r\n";
    writeTextFile(wideFromUtf8(S().dataDir + "config.ini"), oss.str());
}

void RadioEngine::loadCookieFile() {
    auto& st = S();
    std::string ck = readTextFile(wideFromUtf8(st.dataDir + "cookie.txt"));
    while (!ck.empty() && (ck.back() == '\r' || ck.back() == '\n' || ck.back() == ' ')) ck.pop_back();
    if (!ck.empty()) {
        st.api.setCookie(ck);
        log("Loaded saved cookie from cookie.txt (" + std::to_string(ck.size()) + " bytes)");
    }
}

void RadioEngine::saveCookieFile(const std::string& cookie) {
    writeTextFile(wideFromUtf8(S().dataDir + "cookie.txt"), cookie);
    log("Saved NetEase cookie to cookie.txt (" + std::to_string(cookie.size()) + " bytes)");
}

void RadioEngine::setGameState(bool inCar, const std::string& radioText) {
    std::lock_guard<std::mutex> lk(S().mu);
    S().inCar = inCar;
    S().gameRadioText = radioText;
}

void RadioEngine::setReception(bool audible, bool automatic, bool frozen, float vehicleGain) {
    auto& st = S();
    bool resume = false;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        // Update even when tuning is unchanged. Never lift attenuation before muting.
        if (audible && st.useAudio) st.audio.setVehicleGain(vehicleGain);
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
            st.nextAudio = {};
            ++st.playGen;
            st.loading = false;
            if (st.useAudio) st.audio.setAudible(false);
            armClock(st, now);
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

bool RadioEngine::qrCreate(std::string& outKey, std::string& outUrl, std::string& outErr) {
    if (!S().api.qrCreateKey(outKey, outErr)) return false;
    outUrl = "https://music.163.com/login?codekey=" + outKey;
    return true;
}

QrCheckResult RadioEngine::qrCheck(const std::string& key) {
    std::vector<std::string> setCookies;
    QrCheckResult res = S().api.qrCheck(key, setCookies);
    if (res.code == 803) {
        std::string fullCk = S().api.getCookie();
        saveCookieFile(fullCk);
        refreshAccountAsync();
    }
    return res;
}

bool RadioEngine::setRawCookie(const std::string& rawCookie, std::string& outErr) {
    if (rawCookie.empty()) {
        outErr = "Cookie 不能为空";
        return false;
    }
    S().api.setCookie(rawCookie);
    AccountInfo acc = S().api.getAccount();
    if (!acc.loggedIn) {
        outErr = "Cookie 无效或已过期（未获取到网易云账号信息，请确认包含 MUSIC_U）";
        return false;
    }
    saveCookieFile(S().api.getCookie());
    refreshAccountAsync();
    return true;
}

void RadioEngine::logout() {
    auto& st = S();
    st.api.setCookie("");
    DeleteFileW(wideFromUtf8(st.dataDir + "cookie.txt").c_str());
    {
        std::lock_guard<std::mutex> lk(st.mu);
        ++st.prefetchEpoch;
        st.nextAudio = {};
        st.account = AccountInfo{};
        st.playlists = buildBuiltinPlaylists(false, {});
        st.statusHint = "已退出登录，请网页扫码重新登录";
    }
    log("Logged out and removed cookie.txt");
}

void RadioEngine::refreshAccountAsync() {
    postTask([this]() {
        this->refreshAccountLocked();
        bool loggedIn = false;
        std::string curPl;
        {
            std::lock_guard<std::mutex> lk(S().mu);
            loggedIn = S().account.loggedIn;
            curPl = S().currentPlaylistId;
        }
        if (loggedIn && (curPl.empty() || curPl == "3778678")) {
            this->loadPlaylistSync("daily", false);
        }
    });
}

void RadioEngine::refreshAccountLocked() {
    auto& st = S();
    AccountInfo acc = st.api.getAccount();
    std::vector<Playlist> userLists;
    if (acc.loggedIn) {
        userLists = st.api.getUserPlaylists(acc.uid);
        log("Logged in as: " + acc.nickname + " (uid=" + std::to_string(acc.uid) + ", playlists=" + std::to_string(userLists.size()) + ")");
    } else {
        log("Not logged in (guest mode with public charts)");
    }
    auto merged = buildBuiltinPlaylists(acc.loggedIn, userLists);
    {
        std::lock_guard<std::mutex> lk(st.mu);
        if (st.account.uid != acc.uid) { ++st.prefetchEpoch; st.nextAudio = {}; }
        st.account = acc;
        st.playlists = std::move(merged);
        if (acc.loggedIn) {
            st.statusHint = "已登录：" + acc.nickname;
        } else {
            st.statusHint = "未登录（按 F5 打开网页扫码登录）";
        }
    }
    if (acc.loggedIn) {
        notify("网易云电台：已登录账号「" + acc.nickname + "」");
    }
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
        request = ++st.playlistRequest;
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
        st.statusHint = err.empty() ? "加载失败，保留原歌单" : err;
        log("loadPlaylist failed (" + playlistId + "): " + st.statusHint);
        return;
    }

    uint64_t generation;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        if (!st.running || request != st.playlistRequest) return;
        const bool pausedDuringLoad = st.lastPause == request;
        generation = ++st.playGen;
        if (st.useAudio) st.audio.pause();
        st.queue = std::move(tracks);
        st.queueOwner = st.account.uid;
        st.currentPlaylistId = playlistId;
        st.currentPlaylistName = plName;
        int first = 0;
        if (st.config.playMode == MODE_SHUFFLE)
            first = std::uniform_int_distribution<int>(0, int(st.queue.size()) - 1)(st.rng);
        selectTrack(st, first);
        st.order.reset(int(st.queue.size()), first, st.rng());
        st.config.lastPlaylistId = playlistId;
        if (request == 1) {
            restore(st);
            autoPlay = st.autoStart && !st.userPaused;
        }
        if (pausedDuringLoad) { st.userPaused = true; autoPlay = false; }
        st.started = autoPlay;
        if (!autoPlay) st.leftAt = 0;
        st.loading = autoPlay && st.audible;
        st.statusHint = "已加载：" + plName + "（" + std::to_string(st.queue.size()) + " 首）";
        saveConfig(st.config);
    }
    log("Loaded playlist (" + playlistId + ")");
    if (autoPlay) startTrackSync(generation);
}

void RadioEngine::playTrackAt(int index) {
    auto& st = S();
    uint64_t gen;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        if (index < 0 || index >= int(st.queue.size())) return;
        ++st.playlistRequest;
        gen = ++st.playGen;
        if (st.useAudio) st.audio.pause();
        selectTrack(st, index);
        st.order.reset(int(st.queue.size()), index, st.rng());
    }
    postTask([this, gen]() { startTrackSync(gen); });
}

void RadioEngine::playSingleTrack(const Track& t) {
    auto& st = S();
    uint64_t gen;
    {
        std::lock_guard<std::mutex> lk(st.mu);
        auto it = std::find_if(st.queue.begin(), st.queue.end(), [&](const Track& x) {return x.id == t.id;});
        int index = int(it - st.queue.begin());
        if (it == st.queue.end()) {
            st.queue.push_back(t);
            if (st.currentPlaylistName.empty()) st.currentPlaylistName = "搜索播放";
        }
        ++st.playlistRequest;
        gen = ++st.playGen;
        if (st.useAudio) st.audio.pause();
        selectTrack(st, index);
        st.order.reset(int(st.queue.size()), index, st.rng());
    }
    postTask([this, gen]() { startTrackSync(gen); });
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
    const auto cancelled = [&] { return !st.running || st.playGen != gen; };
    {
        std::lock_guard<std::mutex> lk(st.mu);
        if (!st.running || gen != st.playGen || !st.audible || st.userPaused || st.currentIndex < 0) return;
        st.mediaGen = 0;
        track = st.queue[st.currentIndex];
        quality = st.config.quality;
        if (st.nextAudio.generation + 1 == gen && st.nextAudio.song == track.id &&
            st.nextAudio.quality == quality && st.account.uid == st.queueOwner)
            prepared = std::move(st.nextAudio);
        st.nextAudio = {};
        st.artPath.clear();
        st.bgPath.clear();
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
    if (localAudio.empty()) {
        std::string audioUrl, audioType, err;
        if (!st.api.getSongUrl(track.id, quality, audioUrl, urlDurMs, audioType, err, cancelled)) {
            failed(err);
            return;
        }
        if (cancelled()) return;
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

    // Start playback first: slow artwork cannot delay a prepared track.
    {
        std::lock_guard<std::mutex> lk(st.mu);
        if (cancelled() || !st.audio.needsArtwork() || st.config.cardMode == CARD_OFF) return;
        auto it = st.artCache.find(track.id);
        if (it != st.artCache.end()) {
            st.artPath = it->second.first;
            st.bgPath = it->second.second;
            return;
        }
        if (track.coverUrl.empty() || st.artCache.size() >= 64) return;
    }
    const auto rawImg = st.cacheDirW + L"raw_cover.jpg";
    std::string url = track.coverUrl;
    if (url.find('?') == std::string::npos) url += "?param=240y240";
    if (!st.api.downloadToFile(url, rawImg, 4u << 20, cancelled)) return;
    const auto art = st.cacheDirW + L"art-" + std::to_wstring(track.id);
    const auto cover = art + L"-cover.png";
    const auto bg = art + L"-bg.png";
    if (!cancelled() && st.audio.buildCoverAndBg(rawImg, cover, bg)) {
        const auto path = GetFileAttributesW(bg.c_str()) != INVALID_FILE_ATTRIBUTES ? utf8FromWide(bg) : "";
        std::lock_guard<std::mutex> lk(st.mu);
        if (!cancelled()) {
            st.artPath = utf8FromWide(cover);
            st.bgPath = path;
            st.artCache[track.id] = {st.artPath, st.bgPath};
        }
    }
    DeleteFileW(rawImg.c_str());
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

void RadioEngine::updateConfig(const Config& cfg) {
    auto& st = S();
    Config saved = cfg;
#ifdef NER_GAME_HOST
    saved.triggerMode = TRIG_NATIVE;
#endif
    {
        std::lock_guard<std::mutex> lk(st.mu);
        saved.lastPlaylistId = st.config.lastPlaylistId;
        saved.playMode = std::clamp(saved.playMode, 0, 2);
        const auto now = clockMs();
        settle(st, now);
        if (saved.playMode == MODE_SHUFFLE && st.config.playMode != MODE_SHUFFLE)
            st.order.reset(static_cast<int>(st.queue.size()), st.currentIndex, st.rng());
        if (saved.quality != st.config.quality || saved.playMode != st.config.playMode ||
            saved.enabled != st.config.enabled || saved.triggerMode != st.config.triggerMode) {
            ++st.prefetchEpoch;
            st.nextAudio = {};
        }
        st.config = saved;
        armClock(st, now);
        saveConfig(saved);
    }
    if (st.useAudio) st.audio.setVolume(saved.volume);
}

void RadioEngine::setVolume(int pct) {
    pct = std::max(0, std::min(100, pct));
    Config c = getConfig();
    c.volume = pct;
    updateConfig(c);
}

void RadioEngine::setPlayMode(int mode) {
    Config c = getConfig();
    c.playMode = std::max(0, std::min(2, mode));
    updateConfig(c);
}

void RadioEngine::setQuality(int qual) {
    Config c = getConfig();
    c.quality = std::max(0, std::min(2, qual));
    updateConfig(c);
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
        out.artPath = st.artPath;
        out.bgPath = st.bgPath;
        out.statusHint = st.statusHint;
        out.account = st.account;
        out.config = st.config;
        out.activeWebPort = st.activeWebPort;
        out.inCar = st.inCar;
        out.gameRadioText = st.gameRadioText;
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

const char* RadioEngine::iconPath(int idx) {
    return S().audio.iconPath(idx);
}

#ifdef NER_PCM_SOURCE
uint32_t RadioEngine::readPcm(float* output, uint32_t frames) {
    return S().audio.readPcm(output, frames);
}
#endif

}  // namespace radio
