#pragma once

#include "radio_engine.h"
#include <algorithm>
#include <numeric>
#include <random>

namespace radio {

struct Cursor {
    int index;
    int64_t offset;
};

// Random launch samples a point on the playlist timeline, not a shuffle order.
// A partial timeline has no well-defined length: give each entry the same chance at 0.
inline Cursor randomLaunch(const std::vector<Track>& queue, std::mt19937& rng) {
    if (queue.empty()) return {-1, 0};
    int64_t total = 0;
    for (const auto& track : queue) {
        if (track.durationMs <= 0 || track.durationMs > INT64_MAX - total)
            return {std::uniform_int_distribution<int>(0, int(queue.size()) - 1)(rng), 0};
        total += track.durationMs;
    }
    auto point = std::uniform_int_distribution<int64_t>(0, total - 1)(rng);
    for (size_t index = 0; index < queue.size(); ++index) {
        if (point < queue[index].durationMs) return {int(index), point};
        point -= queue[index].durationMs;
    }
    return {0, 0};
}

// One in-memory sequence for elapsed time and navigation within a session.
// Only the first two slots may change at a round boundary;
// the previous last slot is therefore independent of earlier rounds.
struct PlayOrder {
    uint32_t seed = 0;
    uint64_t round = 0;
    int first = 0;
    int pos = 0;
    std::vector<int> slots;

    // A slot may have been skipped by a burst of keypresses or a failed load.
    // Only remember positions the player actually reached, not every scheduled slot.
    std::vector<uint64_t> heard;
    void remember() {
        if (slots.empty()) return;
        const uint64_t key = round * slots.size() + pos;
        auto where = std::lower_bound(heard.begin(), heard.end(), key);
        if (where == heard.end() || *where != key) heard.insert(where, key);
        if (heard.size() > 128) heard.erase(heard.begin());
    }

    int navigate(int index, int size, int mode, bool fm, int direction) {
        if (mode != MODE_SHUFFLE || slots.empty()) return step(index, size, mode, fm, direction);
        const uint64_t key = round * slots.size() + pos;
        auto it = std::lower_bound(heard.begin(), heard.end(), key);
        if (direction < 0) {
            if (it == heard.begin()) return index;
            --it;
        } else {
            if (it != heard.end() && *it == key) ++it;
            if (it == heard.end()) return step(index, size, mode, fm);
        }
        round = *it / slots.size();
        pos = int(*it % slots.size());
        deal(size);
        return slots[pos];
    }

    void deal(int size) {
        auto shuffled = [&](uint64_t r) {
            std::vector<int> v(size);
            std::iota(v.begin(), v.end(), 0);
            std::seed_seq init{seed, uint32_t(r), uint32_t(r >> 32)};
            std::mt19937 rng(init);
            if (!r || size <= 2) {
                std::swap(v.front(), v[first]);
                std::shuffle(v.begin() + 1, v.end(), rng);
            } else {
                std::shuffle(v.begin(), v.end(), rng);
            }
            return v;
        };
        slots = shuffled(round);
        if (size > 2 && round && slots.front() == shuffled(round - 1).back())
            std::swap(slots[0], slots[1]);
    }

    void reset(int size, int index, uint32_t newSeed) {
        seed = newSeed;
        round = 0;
        first = index;
        pos = 0;
        slots.clear();
        heard.clear();
        if (index >= 0 && index < size) deal(size);
    }

    int step(int index, int size, int mode, bool fm, int direction = 1) {
        if (!size) return -1;
        if (mode != MODE_SHUFFLE) {
            if (fm && direction > 0 && index + 1 == size) return -1;
            return (index + direction + size) % size;
        }
        if (static_cast<int>(slots.size()) != size || slots[pos] != index) reset(size, index, seed);
        if (direction < 0) {
            if (pos > 0) --pos;
            else if (round) { --round; deal(size); pos = size - 1; }
        } else if (pos + 1 < size) {
            ++pos;
        } else {
            if (fm) return -1;
            ++round;
            deal(size);
            pos = 0;
        }
        return slots[pos];
    }
};

inline Cursor advanceClock(const std::vector<Track>& queue, Cursor cur, int64_t elapsed,
                           int mode, bool fm, PlayOrder& order) {
    const int size = static_cast<int>(queue.size());
    if (cur.index < 0 || cur.index >= size || elapsed <= 0) return cur;
    if (mode == MODE_SINGLE_LOOP || (size == 1 && !fm)) {
        const auto length = queue[cur.index].durationMs;
        if (length > 0) cur.offset = (cur.offset + elapsed) % length;
        return cur;
    }
    int64_t cycle = 0;
    if (!fm) {
        for (const auto& t : queue) {
            if (t.durationMs <= 0 || t.durationMs > INT64_MAX - cycle) { cycle = 0; break; }
            cycle += t.durationMs;
        }
    }
    if (cycle && mode == MODE_LIST_LOOP) elapsed %= cycle;
    for (;;) {
        // Each full shuffle round has the same total length, not the same first song.
        if (cycle && mode == MODE_SHUFFLE && !cur.offset && !order.pos && elapsed >= cycle) {
            order.round += elapsed / cycle;
            elapsed %= cycle;
            order.deal(size);
            cur.index = order.slots.front();
        }
        const int64_t duration = queue[cur.index].durationMs;
        if (duration <= 0) return cur;
        const auto remaining = (std::max)(int64_t(0), duration - cur.offset);
        if (elapsed < remaining) { cur.offset += elapsed; return cur; }
        elapsed -= remaining;
        cur = {order.step(cur.index, size, mode, fm), 0};
        if (cur.index < 0 || !elapsed) return cur;
    }
}

}  // namespace radio
