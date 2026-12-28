#include "netease_radio/source.h"
#include "radio_engine.h"
#include <algorithm>
#include <atomic>
#include <cstring>

namespace {
std::atomic<bool> active{false};
bool used = false;
bool carry = false;
bool pauseOnExit = true;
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
        pauseOnExit = cfg.pauseOnExit;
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

void ner_vehicle(int inCar, int tuned, int frozen, int continuing) {
    if (!active) return;
    const bool before = carry;
    static bool wasFrozen = false;
    if (!frozen) carry = inCar ? tuned != 0 : carry && !pauseOnExit && continuing;
    if (carry == before && wasFrozen == (frozen != 0)) return;
    wasFrozen = frozen != 0;
    try {
        radio::RadioEngine::instance().setReception(carry && !frozen, true, frozen != 0);
    } catch (...) {
        carry = false;
        wasFrozen = true;
        radio::RadioEngine::instance().setReception(false, false, true);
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
