// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Rng.hpp"

#include <bit>
#include <cassert>

namespace kr::core {

namespace {

// The multiplier of the 64-bit linear congruential generator inside PCG32 (Knuth's MMIX constant).
constexpr uint64_t kPcgMultiplier = 6364136223846793005ULL;

} // namespace

Rng::Rng(uint64_t initState, uint64_t initSeq) : inc_((initSeq << 1u) | 1u)
{
    // As pcg32_srandom_r: one step from state 0 mixes the increment in, then the caller's state is added and a second
    // step scrambles it. The increment must be odd for the generator to have its full period.
    nextU32();
    state_ += initState;
    nextU32();
}

uint32_t Rng::nextU32()
{
    const uint64_t oldState = state_;
    state_ = oldState * kPcgMultiplier + inc_;
    // XSH RR: fold the high bits of the old state down, then rotate by its top five bits. The output comes from the
    // old state, so the next step's multiply can start before this result is used.
    const auto xorShifted = static_cast<uint32_t>(((oldState >> 18u) ^ oldState) >> 27u);
    const auto rotation = static_cast<int>(oldState >> 59u);
    return std::rotr(xorShifted, rotation);
}

uint32_t Rng::nextBelow(uint32_t bound)
{
    assert(bound >= 1);
    // Lemire's method. The high half of draw * bound lies in [0, bound), but 2^32 is not a multiple of bound, so some
    // results are reached by one more draw value than the rest. The surplus draws are exactly those whose low half is
    // below 2^32 mod bound, so they are thrown away and redrawn. The modulo is only computed when the cheap test
    // (low < bound) cannot rule a rejection out.
    uint64_t product = static_cast<uint64_t>(nextU32()) * bound;
    auto low = static_cast<uint32_t>(product);
    if (low < bound) {
        const uint32_t threshold = (0u - bound) % bound; // 2^32 mod bound, computed without 64-bit division
        while (low < threshold) {
            product = static_cast<uint64_t>(nextU32()) * bound;
            low = static_cast<uint32_t>(product);
        }
    }
    return static_cast<uint32_t>(product >> 32u);
}

int32_t Rng::nextRange(int32_t lo, int32_t hi)
{
    assert(lo <= hi);
    // Unsigned arithmetic throughout: hi - lo overflows int32_t for wide ranges, but wraps harmlessly as uint32_t. The
    // span is 0 only for the full range [INT32_MIN, INT32_MAX] (2^32 values), where one raw draw is already uniform.
    const uint32_t span = static_cast<uint32_t>(hi) - static_cast<uint32_t>(lo) + 1u;
    const uint32_t offset = span == 0 ? nextU32() : nextBelow(span);
    return static_cast<int32_t>(static_cast<uint32_t>(lo) + offset);
}

float Rng::nextFloat01()
{
    return static_cast<float>(nextU32() >> 8u) * 0x1p-24f;
}

Rng Rng::fromRaw(uint64_t state, uint64_t increment)
{
    Rng rng;
    rng.state_ = state;
    rng.inc_ = increment | 1u; // PCG requires an odd increment (see the comment on fromRaw in Rng.hpp)
    return rng;
}

} // namespace kr::core
