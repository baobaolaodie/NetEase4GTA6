#include "netease_radio/source.h"
#include "radio_engine.h"
#include <algorithm>
#include <atomic>
#include <cstring>

namespace {
std::atomic<bool> active{false};
bool used = false;
int language = 0;

void copyField(char* out, uint32_t capacity, const std::string& text) {
    if (!out || !capacity) return;
    size_t n = std::min<size_t>(text.size(), capacity - 1);
    while (n && n < text.size() && (text[n] & 0xc0) == 0x80) --n;
    std::memcpy(out, text.data(), n);
    out[n] = 0;
}
}  // namespace

int ner_start(const char* dir) {
    if (used || !dir || !*dir || dir[1] != ':' || (dir[2] != '\\' && dir[2] != '/')) return 0;
    used = true;
    auto& engine = radio::RadioEngine::instance();
    try {
        if (!engine.start(dir, true, true)) return 0;
        const auto cfg = engine.getConfig();
        language = cfg.stationLanguage == "zh-CN" ? 1 : cfg.stationLanguage == "zh-TW" ? 2 : cfg.stationLanguage == "en" ? 3 : 0;
        active = true;
        return 1;
    } catch (...) {
        // A partially started worker must not escape across the C boundary.
    }
    engine.stop();
    return 0;
}

int ner_station_language() { return language; }

void ner_reception(int requested, int frozen, uint32_t idleMs) {
    // Transient mixer callback gaps are debounced by the game host. Backdate the
    // off-air clock to the first missed callback so the grace does not lose time.
    if (!active) return;
    static bool receiving = false, wasFrozen = false;
    const bool next = requested && !frozen;
    if (receiving == next && wasFrozen == (frozen != 0)) return;
    try {
        radio::RadioEngine::instance().setReception(next, true, frozen != 0, idleMs);
        receiving = next;
        wasFrozen = frozen != 0;
    } catch (...) {
        receiving = false;
        wasFrozen = true;
        radio::RadioEngine::instance().setReception(false, false, true, 0);
    }
}

uint32_t ner_read(float* stereo, uint32_t frames) {
    if (!stereo || !frames) return 0;
    if (active) return radio::RadioEngine::instance().readPcm(stereo, frames);
    std::fill_n(stereo, size_t(frames)*2, 0.f);
    return 0;
}

int ner_track(char* title, uint32_t titleSize, char* artist, uint32_t artistSize) {
    if (title && titleSize) *title = 0;
    if (artist && artistSize) *artist = 0;
    if (!active) return 0;
    try {
        std::string name, singer;
        if (!radio::RadioEngine::instance().nowPlaying(name, singer)) return 0;
        copyField(title, titleSize, name);
        copyField(artist, artistSize, singer);
        return 1;
    } catch (...) { return 0; }
}
void ner_stop() {
    if (active.exchange(false)) radio::RadioEngine::instance().stop();
}
