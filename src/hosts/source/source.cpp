#include "netease_radio/source.h"
#include "radio_engine.h"
#include "web_server.h"
#include <algorithm>
#include <atomic>
#include <cstring>

namespace {
std::atomic<bool> active{false};
bool used = false;
bool carry = false;
std::atomic<bool> selectedInCar{false};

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
        engine.start(dir, true, true);
        const int port = radio::WebServer::instance().start(engine.getConfig().webPort);
        if (port) { active = true; return port; }
    } catch (...) {
        // A partially started worker must not escape across the C boundary.
    }
    radio::WebServer::instance().stop();
    engine.stop();
    return 0;
}

void ner_reception(int selected, int frozen) {
    if (!active) return;
    auto& engine = radio::RadioEngine::instance();
    try {
        const auto cfg = engine.getConfig();
        engine.setReception(selected && cfg.enabled && !frozen, true, frozen != 0);
    } catch (...) { engine.setReception(false, false, true); }
}

void ner_vehicle(int in_car, int tuned, int frozen, int continuing) {
    if (!active) return;
    auto& engine = radio::RadioEngine::instance();
    try {
        const auto cfg = engine.getConfig();
        const bool here = cfg.enabled && in_car && tuned && !frozen;
        if (!cfg.enabled) carry = false;
        else if (!frozen) carry = here || (carry && !in_car && !cfg.pauseOnExit && continuing);
        selectedInCar = here;
        engine.setGameState(in_car != 0, frozen ? "游戏暂停或加载" : here ? "网易云音乐" :
                            in_car ? "未收听网易云" : carry ? "原车辆继续播放" : "步行中");
        engine.setReception(carry && !frozen, true, frozen != 0);
    } catch (...) {
        carry = selectedInCar = false;
        engine.setReception(false, false, true);
    }
}

int ner_selected() { return active && selectedInCar ? 1 : 0; }

void ner_command(int code) {
    if (!ner_selected()) return;
    try {
        auto& engine = radio::RadioEngine::instance();
        switch (code) {
        case 1: engine.togglePlayPause(); break;
        case 2: engine.next(); break;
        case 3: engine.prev(); break;
        }
    } catch (...) { /* No C++ exception crosses the host boundary. */ }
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
        const auto state = radio::RadioEngine::instance().getSnapshot();
        if (!state.playing || !state.hasTrack) return 0;
        copyField(title, titleSize, state.currentTrack.title);
        copyField(artist, artistSize, state.currentTrack.artist);
        return 1;
    } catch (...) { return 0; }
}

void ner_stop() {
    if (!active.exchange(false)) return;
    radio::WebServer::instance().stop();
    radio::RadioEngine::instance().stop();
}
