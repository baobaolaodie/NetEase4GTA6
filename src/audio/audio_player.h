#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace radio {

// One backend per target: local playback or decoded stereo PCM, never both.
class AudioPlayer {
public:
    AudioPlayer();
    ~AudioPlayer();

    void init(const std::wstring& cacheDir, std::function<void(uint64_t)> onTrackEnded);
    void shutdown();

    bool loadAndPlay(const std::wstring& filePath, bool startPlaying, int64_t offsetMs = 0, uint64_t generation = 0);
    void setAudible(bool audible);
    bool seek(int64_t ms);
    void play();
    void pause();
    void stop();
    void setVolume(int pct);
    void setVehicleGain(float gain);

    bool isPlaying() const;
    bool isPaused() const;
    int64_t getPositionMs() const;
    int64_t getDurationMs() const;

#ifdef NER_PCM_SOURCE
    uint32_t readPcm(float* output, uint32_t frames);
    bool decodeFailed() const;
#endif
    bool needsArtwork() const;
    bool buildCoverAndBg(const std::wstring& rawImagePath, const std::wstring& outCoverPng, const std::wstring& outBgPng);
    const char* iconPath(int idx) const;  // 0=play, 1=pause, 2=prev, 3=next

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

}  // namespace radio
