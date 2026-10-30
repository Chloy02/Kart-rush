#pragma once

#include <cstdint>

namespace r1 {

// Small deterministic RNG (xorshift32) so every run builds the same arena.
struct Rng {
    uint32_t state;

    explicit Rng(uint32_t seed) : state(seed ? seed : 0x9E3779B9u) {}

    uint32_t next()
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }
    float uniform() { return static_cast<float>(next() >> 8) * (1.0f / 16777216.0f); }
    float range(float lo, float hi) { return lo + (hi - lo) * uniform(); }
    int irange(int lo, int hiInclusive) { return lo + static_cast<int>(next() % static_cast<uint32_t>(hiInclusive - lo + 1)); }
};

} // namespace r1
