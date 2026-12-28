#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace radio {

// Raw stereo PCM only. The vehicle mixer owns volume.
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

    bool isPlaying() const;
    bool isPaused() const;
    int64_t getPositionMs() const;
    int64_t getDurationMs() const;

    uint32_t readPcm(float* output, uint32_t frames);
    bool decodeFailed() const;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

}  // namespace radio
