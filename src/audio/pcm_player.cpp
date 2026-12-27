// The caller consumes 48 kHz stereo float frames. Only the producer touches Media Foundation.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <algorithm>
#include <array>
#include <condition_variable>
#include <mutex>
#include <thread>
#include "audio_player.h"
#include "com_ptr.h"

namespace radio {
namespace {
constexpr uint32_t Rate = 48000;
constexpr uint32_t Capacity = Rate / 2;  // 192 kB, irrespective of track length.

bool openFile(IMFSourceReader** out, const std::wstring& path, int64_t offset, int64_t& length) {
    if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, out))) return false;
    IMFSourceReader& reader = **out;
    const DWORD audio = MF_SOURCE_READER_FIRST_AUDIO_STREAM;
    ComPtr<IMFMediaType> format;
    if (FAILED(MFCreateMediaType(format.put())) ||
        FAILED(format->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio)) ||
        FAILED(format->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float)) ||
        FAILED(format->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2)) ||
        FAILED(format->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, Rate)) ||
        FAILED(format->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 32)) ||
        FAILED(reader.SetCurrentMediaType(audio, nullptr, format.get()))) return false;
    PROPVARIANT value{};
    if (SUCCEEDED(reader.GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &value))) {
        if (value.vt == VT_UI8) length = int64_t(value.uhVal.QuadPart / 10000);
        PropVariantClear(&value);
    }
    ComPtr<IMFMediaType> actual;
    if (FAILED(reader.GetCurrentMediaType(audio, actual.put())) ||
        MFGetAttributeUINT32(actual.get(), MF_MT_AUDIO_NUM_CHANNELS, 0) != 2 ||
        MFGetAttributeUINT32(actual.get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, 0) != Rate ||
        MFGetAttributeUINT32(actual.get(), MF_MT_AUDIO_BITS_PER_SAMPLE, 0) != 32 ||
        !MFCompareFullToPartialMediaType(actual.get(), format.get())) return false;
    if (!offset) return true;
    value.vt = VT_I8; value.hVal.QuadPart = offset * 10000;
    return SUCCEEDED(reader.SetCurrentPosition(GUID_NULL, value));
}
}  // namespace

struct AudioPlayer::Impl {
    mutable std::mutex mu;
    std::condition_variable cv;
    std::thread worker;
    std::function<void(uint64_t)> onEnd;
    std::array<float, Capacity * 2> pcm{};
    uint32_t head = 0, queued = 0;
    bool quitting = false, ready = false, initialized = false;
    bool audible = false, running = false, eof = false, failed = false;
    uint64_t revision = 0, generation = 0;
    int64_t start = 0, length = 0, consumed = 0;
    int volume = 70;
    float gain = 1.0f;
    std::wstring path;

    void reset(int64_t offset) {
        ++revision;
        start = offset; consumed = 0; head = queued = 0;
        eof = failed = false;
        cv.notify_one();
    }

    void decode() {
        ComPtr<IMFSourceReader> reader;
        uint64_t opened = 0;
        std::unique_lock<std::mutex> lock(mu);
        while (!quitting) {
            cv.wait(lock, [&] {
                return quitting || revision != opened || (running && audible && !failed &&
                    (eof ? !queued : queued < Capacity));
            });
            if (quitting) break;
            if (revision != opened) {
                opened = revision;
                const auto file = path; const auto offset = start;
                int64_t duration = 0;
                lock.unlock();
                reader.reset();
                bool ok = !file.empty() && openFile(reader.put(), file, offset, duration);
                lock.lock();
                if (revision == opened) {
                    length = duration;
                    failed = !file.empty() && !ok;
                    if (!ok) running = false;
                }
                continue;
            }
            if (eof) {
                const auto id = generation;
                running = false;
                lock.unlock();
                if (onEnd) onEnd(id);
                lock.lock();
                continue;
            }
            lock.unlock();
            DWORD flags = 0; LONGLONG pts = 0;
            ComPtr<IMFSample> sample;
            ComPtr<IMFMediaBuffer> data;
            BYTE* bytes = nullptr; DWORD size = 0;
            bool ok = SUCCEEDED(reader->ReadSample(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr,
                                                    &flags, &pts, sample.put())) &&
                      !(flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED));
            if (ok && sample) ok = SUCCEEDED(sample->ConvertToContiguousBuffer(data.put())) &&
                                   SUCCEEDED(data->Lock(&bytes, nullptr, &size));
            lock.lock();
            if (opened == revision && !quitting) {
                if (!ok || size % 8) { failed = true; running = false; }
                else {
                    const auto frames = size / 8;
                    // A compressed seek may return a sample beginning before the requested time.
                    uint32_t src = 0;
                    if (start && !consumed && !queued && pts < start * 10000)
                        src = uint32_t(std::min<int64_t>(frames, (start * 10000 - pts) * Rate / 10000000));
                    while (src < frames && !quitting && opened == revision) {
                        if (queued == Capacity) { cv.wait(lock); continue; }
                        const auto tail = (head + queued) % Capacity;
                        const auto n = std::min<uint32_t>(frames - src, std::min(Capacity - queued, Capacity - tail));
                        memcpy(pcm.data() + tail * 2, bytes + src * 8, n * 8);
                        queued += n; src += n;
                    }
                    if (opened == revision && flags & MF_SOURCE_READERF_ENDOFSTREAM) eof = true;
                }
            }
            lock.unlock();
            if (bytes) data->Unlock();
            data.reset(); sample.reset();
            lock.lock();
        }
    }

    void loop() {
        const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        const bool mf = com && SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
        { std::lock_guard<std::mutex> lock(mu); initialized = true; ready = mf; }
        cv.notify_one();
        if (mf) { decode(); MFShutdown(); }
        if (com) CoUninitialize();
    }
};

AudioPlayer::AudioPlayer() : impl_(std::make_shared<Impl>()) {}
AudioPlayer::~AudioPlayer() { shutdown(); }
void AudioPlayer::init(const std::wstring&, std::function<void(uint64_t)> onEnd) {
    shutdown();
    impl_ = std::make_shared<Impl>();
    impl_->onEnd = std::move(onEnd);
    impl_->worker = std::thread([this] { impl_->loop(); });
    std::unique_lock<std::mutex> lock(impl_->mu);
    impl_->cv.wait(lock, [&] {return impl_->initialized;});
}

void AudioPlayer::shutdown() {
    { std::lock_guard<std::mutex> lock(impl_->mu); impl_->quitting = true; impl_->running = false; }
    impl_->cv.notify_all();
    if (impl_->worker.joinable()) impl_->worker.join();
}

bool AudioPlayer::loadAndPlay(const std::wstring& file, bool play, int64_t offset, uint64_t generation) {
    auto& s = *impl_; std::lock_guard<std::mutex> lock(s.mu);
    if (!s.ready || s.quitting || file.empty() || offset < 0 || offset > INT64_MAX/10000) return false;
    s.path = file; s.generation = generation; s.length = 0; s.running = play && s.audible;
    s.reset(offset);
    return true;
}

uint32_t AudioPlayer::readPcm(float* out, uint32_t frames) {
    if (!out || !frames) return 0;
    auto& s = *impl_;
    std::fill_n(out, size_t(frames) * 2, 0.0f);
    std::unique_lock<std::mutex> lock(s.mu, std::try_to_lock);
    if (!lock || !s.running || !s.audible || !s.queued) return 0;
    const auto n = std::min(frames, s.queued);
    const float gain = s.gain * s.volume / 100.0f;
    for (uint32_t i = 0; i < n; ++i) {
        out[i*2] = s.pcm[s.head*2] * gain;
        out[i*2+1] = s.pcm[s.head*2+1] * gain;
        if (++s.head == Capacity) s.head = 0;
    }
    s.queued -= n; s.consumed += n;
    s.cv.notify_one();
    return n;
}

void AudioPlayer::setAudible(bool on) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    impl_->audible = on; if (!on) impl_->running = false;
}
bool AudioPlayer::seek(int64_t ms) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (ms < 0 || ms > INT64_MAX/10000 || impl_->path.empty()) return false;
    impl_->reset(ms); return true;
}
void AudioPlayer::play() {
    std::lock_guard<std::mutex> lock(impl_->mu);
    impl_->running = impl_->audible && !impl_->path.empty() && !impl_->failed; impl_->cv.notify_one();
}
void AudioPlayer::pause() { std::lock_guard<std::mutex> lock(impl_->mu); impl_->running = false; }
void AudioPlayer::stop() {
    std::lock_guard<std::mutex> lock(impl_->mu);
    impl_->running = false; impl_->path.clear(); impl_->reset(0);
}
void AudioPlayer::setVolume(int pct) { std::lock_guard<std::mutex> lock(impl_->mu); impl_->volume = std::clamp(pct, 0, 100); }
void AudioPlayer::setVehicleGain(float gain) { std::lock_guard<std::mutex> lock(impl_->mu); impl_->gain = gain; }
bool AudioPlayer::isPlaying() const { std::lock_guard<std::mutex> lock(impl_->mu); return impl_->running && impl_->consumed > 0; }
bool AudioPlayer::isPaused() const { std::lock_guard<std::mutex> lock(impl_->mu); return !impl_->path.empty() && !impl_->running && !impl_->failed; }
int64_t AudioPlayer::getPositionMs() const {
    std::lock_guard<std::mutex> lock(impl_->mu); return impl_->start + impl_->consumed * 1000 / Rate;
}
int64_t AudioPlayer::getDurationMs() const { std::lock_guard<std::mutex> lock(impl_->mu); return impl_->length; }
bool AudioPlayer::decodeFailed() const {
    std::lock_guard<std::mutex> lock(impl_->mu); return impl_->failed;
}
bool AudioPlayer::needsArtwork() const { return false; }
bool AudioPlayer::buildCoverAndBg(const std::wstring&, const std::wstring&, const std::wstring&) { return false; }
const char* AudioPlayer::iconPath(int) const { return ""; }
}  // namespace radio
