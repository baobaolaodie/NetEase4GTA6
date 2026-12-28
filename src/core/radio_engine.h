#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace radio {

enum PlayMode {
    MODE_LIST_LOOP   = 0,  // 列表循环
    MODE_SHUFFLE     = 1,  // 随机播放
    MODE_SINGLE_LOOP = 2,  // 单曲循环
};

enum QualityLevel {
    QUAL_STANDARD = 0,  // 标准 128k
    QUAL_EXHIGH   = 1,  // 极高 320k
    QUAL_LOSSLESS = 2,  // 无损 FLAC
};

struct Track {
    int64_t     id = 0;
    std::string title;
    std::string artist;
    std::string album;
    std::string coverUrl;
    int64_t     durationMs = 0;
};

struct Playlist {
    std::string id;        // numeric playlist ID, or "daily", "fm", "hot", "new", "soar"
    std::string name;
    std::string coverUrl;
    int         trackCount = 0;
    bool        isSpecial = false;
};

struct AccountInfo {
    bool        loggedIn = false;
    bool        unavailable = false; // Transport or response failure, not a signed-out account.
    int64_t     uid = 0;
    std::string nickname;
    std::string avatarUrl;
    int         vipType = 0;
};

struct QrCheckResult {
    int         code = 0;  // 800 expired, 801 waiting, 802 confirming, 803 success
    std::string message;
    std::string nickname;
    std::string avatarUrl;
};

struct Config {
    bool liveRadio = true;
    bool pauseOnExit = true;
    int playMode = MODE_LIST_LOOP;
    int quality = QUAL_EXHIGH;
    int webPort = 16380;
    std::string lastPlaylistId = "daily";
    std::string stationLanguage = "auto";
    int64_t firstTrack = 0;
    int64_t owner = 0;
};

struct Snapshot {
    bool        playing = false;
    bool        paused  = false;
    bool        loading = false;
    bool        hasTrack = false;
    Track       currentTrack;
    int         currentIndex = -1;
    int         queueSize = 0;
    std::string currentPlaylistId;
    std::string currentPlaylistName;
    int64_t     posMs = 0;
    int64_t     durMs = 0;
    uint64_t    stampMs = 0;
    std::string statusHint;
    AccountInfo account;
    std::string authState = "checking";
    Config config;
    int activeWebPort = 16380;
};

class RadioEngine {
public:
    static RadioEngine& instance();

    // A dedicated UTF-8 data directory. Each host exclusively owns its cache.
    bool start(const std::string& dataDir, bool startAudio = true, bool inGame = false);
    void stop();

    std::string dataDir() const;
    std::string cacheDir() const;
    void log(const std::string& msg);

    void setReception(bool audible, bool automatic, bool frozen = false);
    void setActiveWebPort(int port);

    // Account & QR login
    bool qrCreate(std::string& outKey, std::string& outUrl, std::string& outErr);
    QrCheckResult qrCheck(const std::string& key);
    bool logout();
    void refreshAccountAsync();

    // Playlists & Search
    std::vector<Playlist> getPlaylists();
    std::vector<Track>    getQueue();
    void loadPlaylistAsync(const std::string& playlistId, bool autoPlay = true);
    bool playTrackAt(int index);
    bool clearFirstTrack();
    bool playSingleTrack(const Track& t);
    std::vector<Track> searchSongs(const std::string& query, std::string& outErr);

    // Playback controls
    void play();
    void pause();
    void togglePlayPause();
    void next(bool fromAutoEnd = false);
    void prev();

    // Config mutations (auto-saved to config.ini)
    Config getConfig();
    bool updateConfig(const Config& cfg);
    void setPlayMode(int mode);
    uint32_t readPcm(float* output, uint32_t frames);
    Snapshot getSnapshot();
    bool nowPlaying(std::string& title, std::string& artist);

private:
    RadioEngine() = default;
    void requestPlay(bool automatic);
    void loadConfig();
    bool saveConfig(const Config& cfg);
    void loadCookieFile();
    void refreshAccount(uint64_t revision, uint64_t request, bool initial);
    void loadPlaylistSync(const std::string& playlistId, bool autoPlay, uint64_t request = 0);
    void stepTrack(int direction, uint64_t endedGeneration = 0);
    void startTrackSync(uint64_t generation, int hopCount = 0);
    void workerLoop();
};

}  // namespace radio
