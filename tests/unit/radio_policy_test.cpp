// C++17, no game, network, or account required. Compile with the src include path.
#include "radio_policy.h"
#include <cassert>
#include <cstdio>

using namespace radio;

int main() {
    Config cfg;
    Tuning t{true, true, true, true, false, Receiver::On};
    assert(cfg.liveRadio && cfg.triggerMode == TRIG_NATIVE && wantsStation(cfg, t, false));
    cfg.pauseOnExit = false;
    t.power = Receiver::Off;
    assert(!wantsStation(cfg, t, true));
    t.power = Receiver::Unknown;
    assert(!wantsStation(cfg, t, true));
    t.power = Receiver::On;
    t.retuning = true;
    assert(!wantsStation(cfg, t, true));
    t.retuning = false;
    t.selected = false;
    assert(!wantsStation(cfg, t, true));
    t.inCar = false;
    assert(wantsStation(cfg, t, true) && !wantsStation(cfg, t, false));
    cfg.pauseOnExit = true;
    assert(!wantsStation(cfg, t, true));
    cfg.triggerMode = TRIG_RADIO_OFF;
    t.inCar = true;
    t.power = Receiver::Off;
    assert(wantsStation(cfg, t, false));
    cfg.enabled = false;
    assert(!wantsStation(cfg, t, true));

    std::vector<Track> tracks(3);
    tracks[0].durationMs = 180000;
    tracks[1].durationMs = 210000;
    tracks[2].durationMs = 240000;
    PlayOrder order;
    auto clock = [&](int mode, int64_t elapsed, bool fm = false) {
        order.reset(3, 0, 17);
        return advanceClock(tracks, {0, 90000}, elapsed, mode, fm, order);
    };
    auto cursor = clock(MODE_LIST_LOOP, 170000);
    assert(cursor.index == 1 && cursor.offset == 80000);
    cursor = clock(MODE_LIST_LOOP, 540000 + 630000 * 12);
    assert(cursor.index == 0 && cursor.offset == 0);
    cursor = clock(MODE_SINGLE_LOOP, 90000);
    assert(cursor.index == 0 && cursor.offset == 0);
    cursor = clock(MODE_SHUFFLE, 95000);
    assert(cursor.index == order.slots[1] && cursor.index != 0 && cursor.offset == 5000);
    for (int size : {1,2,3,17,200}) {
        order.reset(size, size-1, 17);
        std::vector<Track> q(size);
        std::vector<int> history;
        int current = size-1;
        for (int round = 0; round < 5; ++round) {
            std::vector<bool> seen(size);
            for (int n=0; n<size; ++n) {
                assert(!seen[current]);
                seen[current] = true;
                history.push_back(current);
                int next = order.step(current, size, MODE_SHUFFLE, false);
                assert(size == 1 || next != current);
                current = next;
            }
        }
        while (!history.empty()) {
            int prev = order.step(current, size, MODE_SHUFFLE, false, -1);
            assert(prev == history.back());
            assert(order.step(prev, size, MODE_SHUFFLE, false) == current);
            current = order.step(current, size, MODE_SHUFFLE, false, -1);
            history.pop_back();
        }
    }
    order.reset(5, 0, 28);
    order.remember();
    int skipped = order.navigate(0, 5, MODE_SHUFFLE, false, 1);
    int heard = order.navigate(skipped, 5, MODE_SHUFFLE, false, 1);
    order.remember();
    assert(order.navigate(heard, 5, MODE_SHUFFLE, false, -1) == 0);
    assert(order.navigate(0, 5, MODE_SHUFFLE, false, 1) == heard);

    PlayOrder fast, walked;
    fast.reset(3, 0, 93);
    walked = fast;
    int64_t elapsed = 0;
    int expected = 0;
    for (int i=0; i<10001; ++i) {
        elapsed += tracks[expected].durationMs;
        expected = walked.step(expected, 3, MODE_SHUFFLE, false);
    }
    cursor = advanceClock(tracks, {0, 0}, elapsed + 15000, MODE_SHUFFLE, false, fast);
    assert(cursor.index == expected && cursor.offset == 15000);
    assert(fast.round == walked.round && fast.pos == walked.pos && fast.slots == walked.slots);
    assert(clock(MODE_LIST_LOOP, 540000, true).index == -1);
    tracks[1].durationMs = 0;
    cursor = clock(MODE_LIST_LOOP, 98000);
    assert(cursor.index == 1 && cursor.offset == 0);
    puts("PASS: native reception, power, retune, exit, legacy, live clock, shuffle, FM");
}
