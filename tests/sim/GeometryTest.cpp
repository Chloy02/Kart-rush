// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The geometry primitives of the kart simulation (Task 3): segment distances, the swept sphere against a capsule,
// the kart's chassis segment, clipping a velocity against planes, and the order-independent fixed-point sum. Each
// routine is a hot-path internal that only asserts the simulation's MXCSR, so every case holds a ScopedSimFpState.
#include "sim/world/Geometry.hpp"

#include "core/FpEnv.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "support/MathTestSupport.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <doctest/doctest.h>
#include <set>
#include <span>

using namespace kr::sim;
using kr::core::kHalfPi;
using kr::core::ScopedSimFpState;
using kr::core::Vec3;
using kr::test::hasNaN;
using kr::test::kInf;
using kr::test::kNaN;
using kr::test::nearlyEqual;
using kr::test::sameBits;

TEST_SUITE("sim/geometry") {
TEST_CASE("closestSegmentSegment: crossing segments are 0 apart, at their crossing")
{
    const ScopedSimFpState fpState;
    const Segment p{{-1, 0, 0}, {1, 0, 0}};
    const Segment q{{0, -1, 0}, {0, 1, 0}};
    Vec3 onP;
    Vec3 onQ;
    float s = -1.0f;
    CHECK(closestSegmentSegment(p, q, onP, onQ, &s) == 0.0f);
    CHECK(onP == Vec3{0, 0, 0});
    CHECK(onQ == Vec3{0, 0, 0});
    CHECK(s == 0.5f);
}

TEST_CASE("closestSegmentSegment: parallel segments 1 m apart are 1 apart, with no NaN")
{
    const ScopedSimFpState fpState;
    const Segment p{{0, 0, 0}, {2, 0, 0}};
    const Segment q{{0, 1, 0}, {2, 1, 0}};
    Vec3 onP;
    Vec3 onQ;
    CHECK(closestSegmentSegment(p, q, onP, onQ) == 1.0f);
    CHECK_FALSE(hasNaN(onP));
    CHECK_FALSE(hasNaN(onQ));
    CHECK(onQ.y - onP.y == 1.0f);
}

TEST_CASE("closestSegmentSegment: parallel segments that overlap only partly find the overlap's gap")
{
    const ScopedSimFpState fpState;
    // The overlap is x in [1, 2], so the gap is the perpendicular 0.5, whatever the segments' starts are.
    const Segment p{{0, 0, 0}, {2, 0, 0}};
    const Segment q{{1, 0.5f, 0}, {3, 0.5f, 0}};
    Vec3 onP;
    Vec3 onQ;
    CHECK(nearlyEqual(closestSegmentSegment(p, q, onP, onQ), 0.5f, 1e-6f));
    // The same pair the other way round, and with one segment reversed: the distance does not depend on either.
    CHECK(nearlyEqual(closestSegmentSegment(q, p, onQ, onP), 0.5f, 1e-6f));
    const Segment qReversed{q.b, q.a};
    CHECK(nearlyEqual(closestSegmentSegment(p, qReversed, onP, onQ), 0.5f, 1e-6f));
}

TEST_CASE("closestSegmentSegment: collinear segments with a gap are the gap apart")
{
    const ScopedSimFpState fpState;
    const Segment p{{0, 0, 0}, {1, 0, 0}};
    const Segment q{{3, 0, 0}, {4, 0, 0}};
    Vec3 onP;
    Vec3 onQ;
    CHECK(closestSegmentSegment(p, q, onP, onQ) == 2.0f);
    CHECK(onP == Vec3{1, 0, 0});
    CHECK(onQ == Vec3{3, 0, 0});
}

TEST_CASE("closestSegmentSegment: two zero-length segments are their point distance, with no NaN")
{
    const ScopedSimFpState fpState;
    const Segment p{{1, 2, 3}, {1, 2, 3}};
    const Segment q{{4, 6, 3}, {4, 6, 3}};
    Vec3 onP;
    Vec3 onQ;
    float s = -1.0f;
    CHECK(closestSegmentSegment(p, q, onP, onQ, &s) == 5.0f);
    CHECK(onP == Vec3{1, 2, 3});
    CHECK(onQ == Vec3{4, 6, 3});
    CHECK(s == 0.0f);
}

TEST_CASE("closestSegmentSegment: a point against a segment, either way round")
{
    const ScopedSimFpState fpState;
    const Segment point{{1, 3, 0}, {1, 3, 0}};
    const Segment line{{-2, 0, 0}, {2, 0, 0}};
    Vec3 onP;
    Vec3 onQ;
    CHECK(closestSegmentSegment(point, line, onP, onQ) == 3.0f);
    CHECK(onQ == Vec3{1, 0, 0});
    CHECK(closestSegmentSegment(line, point, onP, onQ) == 3.0f);
    CHECK(onP == Vec3{1, 0, 0});
    // Past the segment's end: the end is the closest point.
    const Segment beyond{{5, 4, 0}, {5, 4, 0}};
    CHECK(closestSegmentSegment(beyond, line, onP, onQ) == 5.0f);
    CHECK(onQ == Vec3{2, 0, 0});
}

TEST_CASE("closestSegmentSegment: identical segments are 0 apart, and the answer is the same both ways round")
{
    const ScopedSimFpState fpState;
    const Segment p{{0.3f, 0.1f, -0.55f}, {0.3f, 0.1f, 0.55f}};
    Vec3 onP;
    Vec3 onQ;
    const float d = closestSegmentSegment(p, p, onP, onQ);
    CHECK(d == 0.0f);
    CHECK_FALSE(hasNaN(onP));
    CHECK_FALSE(hasNaN(onQ));

    const Segment q{{0.0f, 0.5f, 0.2f}, {1.0f, 0.2f, -0.4f}};
    Vec3 a1;
    Vec3 a2;
    Vec3 b1;
    Vec3 b2;
    const float forward = closestSegmentSegment(p, q, a1, a2);
    const float backward = closestSegmentSegment(q, p, b1, b2);
    CHECK(nearlyEqual(forward, backward, 1e-6f));
    CHECK(nearlyEqual(a1, b2, 1e-6f));
    CHECK(nearlyEqual(a2, b1, 1e-6f));
}

TEST_CASE("closestSegmentSegment: skew segments agree with a brute-force search")
{
    const ScopedSimFpState fpState;
    const Segment p{{-1.0f, 0.3f, 0.2f}, {1.5f, -0.2f, 0.4f}};
    const Segment q{{0.2f, 1.0f, -1.0f}, {0.4f, -0.8f, 1.2f}};
    Vec3 onP;
    Vec3 onQ;
    const float d = closestSegmentSegment(p, q, onP, onQ);
    // 200 x 200 samples of the two segments: the closest sampled pair is never closer than the true answer, and
    // within the sampling's own resolution of it.
    float best = 1e9f;
    for (int i = 0; i <= 200; ++i) {
        for (int j = 0; j <= 200; ++j) {
            const float s = static_cast<float>(i) / 200.0f;
            const float t = static_cast<float>(j) / 200.0f;
            best = std::min(best, kr::core::length((p.a + (p.b - p.a) * s) - (q.a + (q.b - q.a) * t)));
        }
    }
    CHECK(d <= best + 1e-6f);
    CHECK(d >= best - 0.02f);
    CHECK(nearlyEqual(kr::core::length(onQ - onP), d, 1e-5f));
}

TEST_CASE("distancePointSegment: perpendicular, past either end, and onto a zero-length segment")
{
    const ScopedSimFpState fpState;
    const Segment s{{0, 0, 0}, {4, 0, 0}};
    CHECK(distancePointSegment({2, 3, 0}, s) == 3.0f);
    CHECK(distancePointSegment({-3, 4, 0}, s) == 5.0f);
    CHECK(distancePointSegment({7, 4, 0}, s) == 5.0f);
    CHECK(distancePointSegment({2, 0, 0}, s) == 0.0f);
    const Segment dot{{1, 1, 1}, {1, 1, 1}};
    CHECK(distancePointSegment({1, 1, 4}, dot) == 3.0f);
}

TEST_CASE("sweepSphereCapsule: a sphere at 60 m/s through the capsule's middle hits at the analytic time")
{
    const ScopedSimFpState fpState;
    // A chassis-sized capsule along Z at x = 5, and a 0.3 m sphere: the contact radius is the sum, 0.75 m.
    const Segment capsule{{5, 0, -0.55f}, {5, 0, 0.55f}};
    const float radiusSum = 0.45f + 0.30f;
    // 60 m/s is 1 m per tick. The sphere starts 1 m from the capsule's surface, and touches it a quarter of the way
    // through the tick: 4 + 1 m x 0.25 + 0.75 = 5.
    float tHit = -1.0f;
    REQUIRE(sweepSphereCapsule({4, 0, 0}, {1, 0, 0}, capsule, radiusSum, tHit));
    CHECK(nearlyEqual(tHit, 0.25f, 1e-3f));
    // The same through the end of the segment, the way a rocket meets a kart head-on: along the capsule's axis, which
    // makes the sweep parallel to the segment.
    const Segment onAxis{{0, 0, -0.55f}, {0, 0, 0.55f}};
    REQUIRE(sweepSphereCapsule({0, 0, -2}, {0, 0, 1.2f}, onAxis, radiusSum, tHit));
    CHECK(nearlyEqual(tHit, (2.0f - 0.55f - 0.75f) / 1.2f, 1e-3f));
}

TEST_CASE("sweepSphereCapsule: a sphere that starts inside, even only just, gives tHit == 0")
{
    const ScopedSimFpState fpState;
    const Segment capsule{{0, 0, -0.55f}, {0, 0, 0.55f}};
    float tHit = -1.0f;
    CHECK(sweepSphereCapsule({0.2f, 0, 0}, {3, 0, 0}, capsule, 0.75f, tHit));
    CHECK(tHit == 0.0f);
    tHit = -1.0f;
    CHECK(sweepSphereCapsule({0, 0, 0}, {0, 0, 0}, capsule, 0.75f, tHit));
    CHECK(tHit == 0.0f);
    // Inside the end cap, past the segment's end.
    tHit = -1.0f;
    CHECK(sweepSphereCapsule({0, 0, 1.2f}, {0, 0, 1}, capsule, 0.75f, tHit));
    CHECK(tHit == 0.0f);
}

TEST_CASE("sweepSphereCapsule: a path 0.01 m outside the contact radius misses, and 0.01 m inside it hits")
{
    const ScopedSimFpState fpState;
    const Segment capsule{{0, 0, -0.55f}, {0, 0, 0.55f}};
    const float radiusSum = 0.75f;
    float tHit = -1.0f;
    // Straight past the capsule along Z, at a perpendicular distance of radiusSum + 0.01.
    CHECK_FALSE(sweepSphereCapsule({0.76f, 0, -3}, {0, 0, 6}, capsule, radiusSum, tHit));
    CHECK(sweepSphereCapsule({0.74f, 0, -3}, {0, 0, 6}, capsule, radiusSum, tHit));
    CHECK(tHit > 0.0f);
    CHECK(tHit < 0.5f);
    // Across it along X.
    CHECK_FALSE(sweepSphereCapsule({-3, 0.76f, 0}, {6, 0, 0}, capsule, radiusSum, tHit));
    CHECK(sweepSphereCapsule({-3, 0.74f, 0}, {6, 0, 0}, capsule, radiusSum, tHit));
    CHECK(nearlyEqual(tHit, (3.0f - std::sqrt(0.75f * 0.75f - 0.74f * 0.74f)) / 6.0f, 1e-3f));
}

TEST_CASE("sweepSphereCapsule: a capsule beyond the displacement, or with none, is a miss")
{
    const ScopedSimFpState fpState;
    const Segment capsule{{5, 0, -0.55f}, {5, 0, 0.55f}};
    float tHit = -1.0f;
    // The surface is 4.25 m away, and the displacement is 4 m: the sweep ends short of it.
    CHECK_FALSE(sweepSphereCapsule({0, 0, 0}, {4, 0, 0}, capsule, 0.75f, tHit));
    // No displacement at all, outside: nothing is touched, and nothing is NaN.
    CHECK_FALSE(sweepSphereCapsule({0, 0, 0}, {0, 0, 0}, capsule, 0.75f, tHit));
    // Moving away.
    CHECK_FALSE(sweepSphereCapsule({3, 0, 0}, {-2, 0, 0}, capsule, 0.75f, tHit));
    // A miss leaves tHit as it was.
    CHECK(tHit == -1.0f);
}

TEST_CASE("sweepSphereCapsule: a zero-length capsule is a sphere")
{
    const ScopedSimFpState fpState;
    const Segment point{{5, 0, 0}, {5, 0, 0}};
    float tHit = -1.0f;
    REQUIRE(sweepSphereCapsule({0, 0, 0}, {10, 0, 0}, point, 1.0f, tHit));
    CHECK(nearlyEqual(tHit, 0.4f, 1e-3f));
}

TEST_CASE("kartSegment: the chassis axis is the local Z axis, plus and minus chassisHalfLen")
{
    const ScopedSimFpState fpState;
    const HandlingDef h;
    KartState k;
    placeKart(k, h, {3, 1, -2}, 0.0f, 0.0f);
    Segment s = kartSegment(h, k);
    CHECK(nearlyEqual(s.a, Vec3{3, 1, -2.55f}, 1e-6f));
    CHECK(nearlyEqual(s.b, Vec3{3, 1, -1.45f}, 1e-6f));
    // Yawed a quarter turn, the kart faces +X.
    placeKart(k, h, {3, 1, -2}, kHalfPi, 0.0f);
    s = kartSegment(h, k);
    CHECK(nearlyEqual(s.a, Vec3{2.45f, 1, -2}, 1e-4f));
    CHECK(nearlyEqual(s.b, Vec3{3.55f, 1, -2}, 1e-4f));
    // The segment is centred on the kart whatever its pose.
    CHECK(nearlyEqual((s.a + s.b) * 0.5f, k.position, 1e-6f));
}

TEST_CASE("kartPairPenetration: overlap of two chassis capsules, and 0 when they are apart")
{
    const ScopedSimFpState fpState;
    const HandlingDef h; // chassisRadius 0.45: the capsules touch at 0.9 m
    KartState a;
    KartState b;
    placeKart(a, h, {0, 0.6f, 0}, 0.0f, 0.0f);
    placeKart(b, h, {0.8f, 0.6f, 0}, 0.0f, 0.0f);
    CHECK(nearlyEqual(kartPairPenetration(h, a, b), 0.1f, 1e-6f));
    CHECK(kartPairPenetration(h, a, b) == kartPairPenetration(h, b, a));
    placeKart(b, h, {1.0f, 0.6f, 0}, 0.0f, 0.0f);
    CHECK(kartPairPenetration(h, a, b) == 0.0f);
    // Nose to tail, the centres 1.9 m apart leave the segments 0.8 m apart: a 0.1 m overlap, and none at 2.0 m.
    placeKart(b, h, {0, 0.6f, 1.9f}, 0.0f, 0.0f);
    CHECK(nearlyEqual(kartPairPenetration(h, a, b), 0.1f, 1e-6f));
    placeKart(b, h, {0, 0.6f, 2.0f}, 0.0f, 0.0f);
    CHECK(kartPairPenetration(h, a, b) == 0.0f);
}

TEST_CASE(
    "kartPairPenetration: two karts at the identical position overlap by the full 2r, with no NaN, either way round")
{
    const ScopedSimFpState fpState;
    const HandlingDef h;
    KartState a;
    KartState b;
    placeKart(a, h, {4, 0.6f, 4}, 1.0f, 0.0f);
    placeKart(b, h, {4, 0.6f, 4}, 1.0f, 0.0f);
    const float pen = kartPairPenetration(h, a, b);
    CHECK(pen == 2.0f * h.chassisRadius);
    CHECK(kartPairPenetration(h, b, a) == pen);
    // The same position at a different heading: the axes cross at their centres.
    placeKart(b, h, {4, 0.6f, 4}, 1.0f + kHalfPi, 0.0f);
    CHECK(nearlyEqual(kartPairPenetration(h, a, b), 2.0f * h.chassisRadius, 1e-6f));
}

TEST_CASE("clipToPlanes: into one plane leaves the tangential part")
{
    const ScopedSimFpState fpState;
    const std::array<Vec3, 1> floor{Vec3{0, 1, 0}};
    CHECK(clipToPlanes({3, -2, 1}, floor) == Vec3{3, 0, 1});
}

TEST_CASE("clipToPlanes: into a 90 degree crease goes along the crease")
{
    const ScopedSimFpState fpState;
    const std::array<Vec3, 2> crease{Vec3{0, 1, 0}, Vec3{0, 0, 1}}; // a floor and a wall
    CHECK(clipToPlanes({3, -2, -4}, crease) == Vec3{3, 0, 0});
    // The order of the planes does not change the answer.
    const std::array<Vec3, 2> swapped{crease[1], crease[0]};
    CHECK(clipToPlanes({3, -2, -4}, swapped) == Vec3{3, 0, 0});
}

TEST_CASE("clipToPlanes: three opposing planes box the velocity in, to zero")
{
    const ScopedSimFpState fpState;
    // Into the corner of a cube: no plane, and no crease, lets any of it through.
    const std::array<Vec3, 3> corner{Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}};
    CHECK(clipToPlanes({-1, -1, -1}, corner) == Vec3{0, 0, 0});
    // A wall on each side of a slot, and the end of it.
    const std::array<Vec3, 3> slot{Vec3{1, 0, 0}, Vec3{-1, 0, 0}, Vec3{0, 0, 1}};
    CHECK(clipToPlanes({1, 0, -1}, slot) == Vec3{0, 0, 0});
}

TEST_CASE("clipToPlanes: away from every plane, or along them, is unchanged, bit for bit")
{
    const ScopedSimFpState fpState;
    const std::array<Vec3, 2> crease{Vec3{0, 1, 0}, Vec3{0, 0, 1}};
    const Vec3 away{3, 2, 1};
    CHECK(sameBits(clipToPlanes(away, crease), away));
    const Vec3 along{-5, 0, 0};
    CHECK(sameBits(clipToPlanes(along, crease), along));
    // No planes at all: nothing to clip against.
    CHECK(sameBits(clipToPlanes(away, std::span<const Vec3>{}), away));
}

TEST_CASE("clipToPlanes: duplicate planes, a zero velocity and parallel planes are all finite")
{
    const ScopedSimFpState fpState;
    const std::array<Vec3, 3> twice{Vec3{0, 1, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}};
    CHECK(clipToPlanes({3, -2, -4}, twice) == Vec3{3, 0, 0});
    const std::array<Vec3, 2> parallel{Vec3{0, 1, 0}, Vec3{0, -1, 0}}; // a floor and a ceiling at the same height
    const Vec3 clipped = clipToPlanes({3, -2, 4}, parallel);
    CHECK_FALSE(hasNaN(clipped));
    CHECK(clipped == Vec3{3, 0, 4});
    CHECK(clipToPlanes({0, 0, 0}, twice) == Vec3{0, 0, 0});
}

namespace {

// Eight vectors of very different sizes and signs: added in float, their sum depends on the order.
constexpr std::array<Vec3, 8> kSamples{Vec3{1.0e-3f, 123.456f, -0.7f}, Vec3{123.456f, -0.7f, 3.0e-5f},
                                       Vec3{-0.7f, 3.0e-5f, 55.25f},   Vec3{3.0e-5f, 55.25f, -17.125f},
                                       Vec3{55.25f, -17.125f, 0.333f}, Vec3{-17.125f, 0.333f, 9.0f},
                                       Vec3{0.333f, 9.0f, 1.0e-3f},    Vec3{9.0f, 1.0e-3f, 123.456f}};

} // namespace

TEST_CASE("FixedAccumulator3: the same 8 vectors in all 40,320 orders sum to bit-identical results")
{
    const ScopedSimFpState fpState;
    std::array<int, 8> order{0, 1, 2, 3, 4, 5, 6, 7};
    FixedAccumulator3 reference;
    for (const Vec3& v : kSamples) {
        reference.add(v);
    }
    const Vec3 expected = reference.get();

    int orders = 0;
    int mismatches = 0;
    std::set<std::array<uint32_t, 3>> floatSums; // the control: plain float addition does not have this property
    do {
        FixedAccumulator3 acc;
        Vec3 plain;
        for (const int i : order) {
            acc.add(kSamples[static_cast<size_t>(i)]);
            plain += kSamples[static_cast<size_t>(i)];
        }
        const Vec3 got = acc.get();
        if (!sameBits(got, expected) || acc.x != reference.x || acc.y != reference.y || acc.z != reference.z) {
            ++mismatches;
        }
        floatSums.insert({kr::test::bitsOf(plain.x), kr::test::bitsOf(plain.y), kr::test::bitsOf(plain.z)});
        ++orders;
    } while (std::next_permutation(order.begin(), order.end()));

    CHECK(orders == 40320);
    CHECK(mismatches == 0);
    // The test would prove nothing if float addition gave one answer too.
    CHECK(floatSums.size() > 1);
    // And the fixed-point sum is the true sum, the same in each component: each of the 8 additions truncates by under
    // 2^-32. The sum of the eight values is 170.21503.
    CHECK(nearlyEqual(expected, Vec3{170.21503f, 170.21503f, 170.21503f}, 2.0e-4f));
}

TEST_CASE("FixedAccumulator3: zero, get, and values that are exact at the 2^32 scale")
{
    const ScopedSimFpState fpState;
    FixedAccumulator3 acc;
    CHECK(acc.zero());
    CHECK(acc.get() == Vec3{0, 0, 0});
    acc.add({0.5f, -2.25f, 1024.0f});
    CHECK_FALSE(acc.zero());
    CHECK(acc.get() == Vec3{0.5f, -2.25f, 1024.0f});
    acc.add({-0.5f, 2.25f, -1024.0f});
    CHECK(acc.zero());
    // Under 2^-32 the value truncates to nothing, toward zero for either sign.
    acc.add({1.0e-11f, -1.0e-11f, 0.0f});
    CHECK(acc.zero());
}

TEST_CASE("FixedAccumulator3: NaN, infinity and huge values saturate instead of overflowing the integer")
{
    const ScopedSimFpState fpState;
    FixedAccumulator3 acc;
    // The NaN goes through a volatile, because a constant NaN is folded by the optimiser: GCC makes the conversion of a
    // compile-time NaN to an integer 0, so the test would pass without the isnan guard, which only the ASan build's
    // float-cast-overflow check would catch.
    volatile float nan = kNaN;
    acc.add({nan, kInf, -kInf});
    const Vec3 got = acc.get();
    CHECK_FALSE(hasNaN(got));
    CHECK(std::isfinite(got.x));
    CHECK(std::isfinite(got.y));
    CHECK(std::isfinite(got.z));
    CHECK(got.x == 0.0f);
    CHECK(got.y > 0.0f);
    CHECK(got.z < 0.0f);
    // An infinity saturates at exactly 2^20, so a wider or narrower limit is noticed.
    CHECK(got.y == 1048576.0f);
    CHECK(got.z == -1048576.0f);
    // Many saturated additions still cannot wrap: sums of the largest accepted value stay within int64.
    FixedAccumulator3 many;
    for (int i = 0; i < 1000; ++i) {
        many.add({1.0e30f, -1.0e30f, 1.0e30f});
    }
    CHECK(many.x > 0);
    CHECK(many.y < 0);
    CHECK(many.z > 0);
}
} // TEST_SUITE("sim/geometry")
