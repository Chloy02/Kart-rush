// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The bots' randomness (M4 D3): a stateless hash of (match seed, seat, tick, salt), never the sim's PCG stream, so a
// decision depends only on the state, the bot's memory, the seed and the tick, and drawing one disturbs nothing.
#pragma once

#include "sim/SimTypes.hpp"

#include <cstdint>

namespace kr::bots {

// SplitMix64's finaliser over x = matchSeed ^ (seat << 56) ^ (salt << 32) ^ tick, each widened to 64 bits before its
// shift (shifting an int or a uint32_t that far would be undefined behaviour).
[[nodiscard]] constexpr uint64_t botHash(uint64_t matchSeed, uint8_t seat, sim::Tick tick, uint32_t salt)
{
    uint64_t x = matchSeed ^ (uint64_t{seat} << 56) ^ (uint64_t{salt} << 32) ^ static_cast<uint64_t>(tick);
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

// [-1, 1), exactly: the top 24 bits x 2^-23 - 1. Every step is exact in float.
[[nodiscard]] constexpr float botUnit(uint64_t h)
{
    return static_cast<float>(h >> 40) * 0x1p-23f - 1.0f;
}

} // namespace kr::bots
