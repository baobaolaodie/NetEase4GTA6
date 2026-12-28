#include "radio_policy.h"
#include <chrono>
#include <cstdio>

int main() {
    std::mt19937 rng(55);
    for (int size : {1, 50, 200}) {
        std::vector<radio::Track> tracks(size);
        for (int i=0; i<size; ++i) tracks[i].durationMs = 120000 + i*1000;
        uint64_t checksum = 0;
        constexpr int samples = 100000;
        const auto start = std::chrono::steady_clock::now();
        for (int i=0; i<samples; ++i) {
            const auto c = radio::randomLaunch(tracks, rng);
            checksum += c.offset + c.index;
        }
        const auto elapsed = std::chrono::steady_clock::now() - start;
        printf("launch size=%d mean=%.3fus checksum=%llu\n",size,
               std::chrono::duration<double,std::micro>(elapsed).count()/samples,
               static_cast<unsigned long long>(checksum));
    }
}
