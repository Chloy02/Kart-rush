// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Rng.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <limits>
#include <vector>

using kr::core::Rng;

namespace {

// Checks successive draws against the expected values, naming the draw that differs.
template <typename Draw, typename T, size_t N> void checkDraws(Draw draw, const T (&expected)[N])
{
    for (size_t i = 0; i < N; ++i) {
        INFO("draw " << i);
        CHECK(draw() == expected[i]);
    }
}

constexpr int32_t kInt32Min = std::numeric_limits<int32_t>::min();
constexpr int32_t kInt32Max = std::numeric_limits<int32_t>::max();

} // namespace

TEST_SUITE("core/rng") {
// The reference values below were produced outside the repository by the upstream pcg_basic.c (pcg-c-basic) for the
// raw generator, and by Lemire's published "nearly divisionless" algorithm run over its output for the bounded
// draws. They pin the exact stream, so replays and snapshots recorded today stay valid if the code is reworked.

TEST_CASE("Rng reproduces the pcg32 reference vector for seed 42, stream 54")
{
    // The pcg32 demo values: pcg32_srandom_r(&rng, 42u, 54u), then pcg32_random_r.
    constexpr uint32_t kExpected[] = {0xa15c02b7u, 0x7b47f409u, 0xba1d3330u, 0x83d2f293u, 0xbfa4784bu, 0xcbed606eu};
    Rng rng(42, 54);

    // The snapshot fields are the reference's pcg32_random_t, so a saved state means the same thing in both.
    CHECK(rng.state() == 0x185706b82c2e03f8ULL);
    CHECK(rng.increment() == 0x6dULL); // (54 << 1) | 1
    checkDraws([&] { return rng.nextU32(); }, kExpected);
}

TEST_CASE("Rng reproduces the pcg32 reference at the seeding extremes")
{
    SUBCASE("seed 0, stream 0")
    {
        constexpr uint32_t kExpected[] = {0xe4c14788u, 0x379c6516u, 0x5c4ab3bbu, 0x601d23e0u, 0x1c382b8cu, 0xd1faab16u};
        Rng rng(0, 0);
        CHECK(rng.state() == 0x5851f42d4c957f2eULL);
        CHECK(rng.increment() == 1u);
        checkDraws([&] { return rng.nextU32(); }, kExpected);
    }
    SUBCASE("every seed bit set")
    {
        constexpr uint32_t kExpected[] = {0x2675c047u, 0x7779a837u, 0xa145aa13u, 0x5f6be726u, 0x523c44c5u, 0x75a406d6u};
        Rng rng(UINT64_MAX, UINT64_MAX);
        CHECK(rng.state() == 0x4f5c17a566d501a5ULL);
        CHECK(rng.increment() == UINT64_MAX);
        checkDraws([&] { return rng.nextU32(); }, kExpected);
    }
    SUBCASE("the stream id keeps 63 bits, so its top bit changes nothing")
    {
        constexpr uint32_t kExpected[] = {0x0f5deba9u, 0x67ae6791u, 0x740c2d19u};
        Rng low(7, 0x7fffffffffffffffULL);
        Rng high(7, 0xffffffffffffffffULL);
        CHECK(low.state() == high.state());
        CHECK(low.increment() == high.increment());
        checkDraws([&] { return low.nextU32(); }, kExpected);
        checkDraws([&] { return high.nextU32(); }, kExpected);
    }
}

TEST_CASE("seed 0, stream 0 still gives a varied sequence")
{
    Rng rng(0, 0);
    std::vector<uint32_t> draws(1000);
    for (uint32_t& draw : draws) {
        draw = rng.nextU32();
    }
    std::sort(draws.begin(), draws.end());
    const auto distinct = std::unique(draws.begin(), draws.end()) - draws.begin();
    CHECK(distinct >= 990);
}

TEST_CASE("equal seeds replay the sequence and different streams diverge")
{
    Rng a(42, 54);
    Rng b(42, 54);
    Rng otherStream(42, 55);
    int replayMismatches = 0;
    int sameAsOtherStream = 0;
    for (int i = 0; i < 1000; ++i) {
        const uint32_t draw = a.nextU32();
        replayMismatches += draw != b.nextU32();
        sameAsOtherStream += draw == otherStream.nextU32();
    }
    CHECK(replayMismatches == 0);
    CHECK(sameAsOtherStream < 10);
}

TEST_CASE("nextBelow(1) is always 0")
{
    Rng rng(1, 1);
    int wrong = 0;
    for (int i = 0; i < 1000; ++i) {
        wrong += rng.nextBelow(1) != 0;
    }
    CHECK(wrong == 0);
}

TEST_CASE("nextBelow stays below its bound")
{
    constexpr uint32_t kBounds[] = {2,           3,           6,           10,          1000,       65537,
                                    0x7fffffffu, 0x80000000u, 0x80000001u, 0xc0000000u, 0xffffffffu};
    Rng rng(2026, 7);
    for (const uint32_t bound : kBounds) {
        uint32_t highest = 0;
        for (int i = 0; i < 1000; ++i) {
            highest = std::max(highest, rng.nextBelow(bound));
        }
        INFO("bound " << bound);
        CHECK(highest < bound);
    }
}

TEST_CASE("nextBelow is unbiased for a bound that does not divide 2^32")
{
    // With bound = 3 * 2^30, `nextU32() % bound` lands half of all draws in the first third of the range, and a
    // multiply-shift without the rejection step makes every residue mod 3 of 0 twice as likely as the others. Both
    // would show up here as 30000/15000/15000 instead of an even 20000 each (standard deviation is about 115).
    constexpr uint32_t kBound = 3u << 30u;
    constexpr int kDraws = 60000;
    constexpr int kPerBucket = kDraws / 3; // exact: the draws divide evenly into three buckets
    // v >> 30u is at most 3 for any uint32_t, so a bad result cannot index out of range
    std::array<int, 4> thirds{};
    std::array<int, 3> residues{};
    Rng rng(99, 3);
    for (int i = 0; i < kDraws; ++i) {
        const uint32_t v = rng.nextBelow(kBound);
        ++thirds[v >> 30u];
        ++residues[v % 3];
    }
    CHECK(thirds[3] == 0);
    for (size_t bucket = 0; bucket < 3; ++bucket) {
        INFO("bucket " << bucket);
        CHECK(thirds[bucket] == doctest::Approx(kPerBucket).epsilon(0.05));
        CHECK(residues[bucket] == doctest::Approx(kPerBucket).epsilon(0.05));
    }
}

TEST_CASE("nextBelow follows Lemire's method exactly, rejected draws included")
{
    // Seed 42, stream 54 throughout. The final state proves how many raw draws were consumed, so it pins the
    // rejection behaviour as well as the results.
    SUBCASE("bound 6")
    {
        constexpr uint32_t kExpected[] = {3, 2, 4, 3, 4, 4, 4, 3, 5, 5};
        Rng rng(42, 54);
        checkDraws([&] { return rng.nextBelow(6); }, kExpected);
        CHECK(rng.state() == 0xf8cb50292a789b06ULL); // 10 raw draws
    }
    SUBCASE("bound 3 * 2^30: two rejected draws in 12 results")
    {
        constexpr uint32_t kExpected[] = {2030371337u, 1551234822u, 1658729966u, 2411420216u, 2565998674u, 2413099713u,
                                          1625554833u, 2895602755u, 639935806u,  374351994u,  2988068380u, 706327317u};
        Rng rng(42, 54);
        checkDraws([&] { return rng.nextBelow(0xc0000000u); }, kExpected);
        CHECK(rng.state() == 0xd2e5409b29636282ULL); // 14 raw draws
    }
    SUBCASE("bound 2^31 + 1: seven rejected draws in 12 results")
    {
        constexpr uint32_t kExpected[] = {1034156548u, 1561237912u, 1710665783u, 1930401837u, 2090608072u, 249567996u,
                                          1992045587u, 470884878u,  365988331u,  237879493u,  1360644789u, 1735080265u};
        Rng rng(42, 54);
        checkDraws([&] { return rng.nextBelow(0x80000001u); }, kExpected);
        CHECK(rng.state() == 0xf565bca5672918d3ULL); // 19 raw draws
    }
}

TEST_CASE("nextRange(5, 5) is 5")
{
    Rng rng(3, 3);
    int wrong = 0;
    for (int i = 0; i < 1000; ++i) {
        wrong += rng.nextRange(5, 5) != 5;
    }
    CHECK(wrong == 0);
}

TEST_CASE("nextRange includes both ends and nothing outside")
{
    Rng rng(11, 13);
    std::vector<int32_t> draws(1000);
    for (int32_t& draw : draws) {
        draw = rng.nextRange(-3, 3);
    }
    CHECK(std::count_if(draws.begin(), draws.end(), [](int32_t v) { return v < -3 || v > 3; }) == 0);
    // Every value turns up, so both ends are reachable.
    for (int32_t value = -3; value <= 3; ++value) {
        INFO("value " << value);
        CHECK(std::count(draws.begin(), draws.end(), value) > 0);
    }
}

TEST_CASE("nextRange follows the reference")
{
    // Seed 42, stream 54: lo + nextBelow(11), so the same raw draws as bound 11 would use.
    constexpr int32_t kExpected[] = {1, 0, 2, 0, 3, 3, 3, 0, 4, 5};
    Rng rng(42, 54);
    checkDraws([&] { return rng.nextRange(-5, 5); }, kExpected);
    CHECK(rng.state() == 0xf8cb50292a789b06ULL); // 10 raw draws, no rejections
}

TEST_CASE("nextRange copes with spans that overflow signed arithmetic")
{
    SUBCASE("the full int32 range is one raw draw per call")
    {
        // The span 2^32 does not fit in 32 bits, and one raw draw is already uniform over it.
        constexpr int32_t kExpected[] = {559678135, -79170551, 974992176, 64156307};
        Rng rng(42, 54);
        checkDraws([&] { return rng.nextRange(kInt32Min, kInt32Max); }, kExpected);
        CHECK(rng.state() == 0xebbf9e97aa16f694ULL); // 4 raw draws
    }
    SUBCASE("a single value at either extreme")
    {
        Rng rng(1, 2);
        CHECK(rng.nextRange(kInt32Min, kInt32Min) == kInt32Min);
        CHECK(rng.nextRange(kInt32Max, kInt32Max) == kInt32Max);
    }
    SUBCASE("wide ranges stay inside their bounds")
    {
        constexpr std::array<std::array<int32_t, 2>, 4> kRanges = {{
            {kInt32Min, 0},
            {0, kInt32Max},
            {kInt32Min, kInt32Max - 1},
            {kInt32Min + 1, kInt32Max},
        }};
        Rng rng(3, 4);
        for (const auto& range : kRanges) {
            int outside = 0;
            for (int i = 0; i < 1000; ++i) {
                const int32_t v = rng.nextRange(range[0], range[1]);
                outside += v < range[0] || v > range[1];
            }
            INFO("range [" << range[0] << ", " << range[1] << "]");
            CHECK(outside == 0);
        }
    }
}

TEST_CASE("nextFloat01 stays in [0, 1) over a million draws")
{
    Rng rng(5, 9);
    int outside = 0;
    float lowest = 1.0f;
    float highest = 0.0f;
    for (int i = 0; i < 1'000'000; ++i) {
        const float v = rng.nextFloat01();
        outside += !(v >= 0.0f && v < 1.0f); // also catches NaN
        lowest = std::min(lowest, v);
        highest = std::max(highest, v);
    }
    CHECK(outside == 0);
    // It spans the interval rather than sitting in one corner of it.
    CHECK(lowest < 0.001f);
    CHECK(highest > 0.999f);
}

TEST_CASE("nextFloat01 is the top 24 bits of a draw scaled by 2^-24")
{
    // 24 bits fill a float's mantissa, so every result is exact. The first value is (0xa15c02b7 >> 8) / 2^24,
    // computed independently.
    CHECK(Rng(42, 54).nextFloat01() == 0.6303101778030396f);

    Rng floats(42, 54);
    Rng bits(42, 54);
    int wrong = 0;
    for (int i = 0; i < 1000; ++i) {
        const float expected = static_cast<float>(bits.nextU32() >> 8u) / 16777216.0f;
        wrong += floats.nextFloat01() != expected;
    }
    CHECK(wrong == 0);
}

TEST_CASE("a snapshot restored with fromRaw continues the identical sequence")
{
    Rng original(42, 54);
    for (int i = 0; i < 100; ++i) {
        original.nextU32();
    }
    Rng restored = Rng::fromRaw(original.state(), original.increment());
    CHECK(restored.state() == original.state());
    CHECK(restored.increment() == original.increment());

    int mismatches = 0;
    for (int i = 0; i < 1000; ++i) {
        mismatches += original.nextU32() != restored.nextU32();
    }
    CHECK(mismatches == 0);
}

TEST_CASE("copying an Rng saves a rollback point")
{
    Rng rng(7, 7);
    const Rng saved = rng;
    std::vector<uint32_t> first(100);
    for (uint32_t& draw : first) {
        draw = rng.nextU32();
    }

    rng = saved;
    int mismatches = 0;
    for (const uint32_t expected : first) {
        mismatches += rng.nextU32() != expected;
    }
    CHECK(mismatches == 0);
}

TEST_CASE("fromRaw makes an even increment odd")
{
    // An even increment would shorten the generator's period, and a snapshot can arrive from outside, so the
    // restored generator behaves as if the increment were the next odd number.
    Rng even = Rng::fromRaw(1234, 4);
    Rng odd = Rng::fromRaw(1234, 5);
    CHECK(even.increment() == 5u);
    int mismatches = 0;
    for (int i = 0; i < 100; ++i) {
        mismatches += even.nextU32() != odd.nextU32();
    }
    CHECK(mismatches == 0);
}
} // TEST_SUITE("core/rng")
