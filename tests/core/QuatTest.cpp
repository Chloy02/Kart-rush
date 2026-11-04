// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Quat.hpp"

#include "support/MathTestSupport.hpp"

#include <cmath>
#include <doctest/doctest.h>

using namespace kr::core;
using namespace kr::test;

namespace {

// sin(45 deg) = cos(45 deg), written out: the value under test must not come from trig
// (libm or det::).
constexpr float kSqrtHalf = 0.70710678f;

// 90 degree rotations about each axis, right-handed.
constexpr Quat kQuarterTurnX{kSqrtHalf, 0, 0, kSqrtHalf};
constexpr Quat kQuarterTurnY{0, kSqrtHalf, 0, kSqrtHalf};
constexpr Quat kQuarterTurnZ{0, 0, kSqrtHalf, kSqrtHalf};

// The pure quaternions i, j, k.
constexpr Quat kI{1, 0, 0, 0};
constexpr Quat kJ{0, 1, 0, 0};
constexpr Quat kK{0, 0, 1, 0};

float norm(Quat q)
{
    return std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
}

} // namespace

// Compile-time checks: if a function loses its constexpr, the build stops here.
static_assert(Quat{}.w == 1.0f);
static_assert(rotate(Quat{0, 1, 0, 0}, Vec3{1, 2, 3}) == Vec3{-1, 2, -3});
static_assert((kI * kJ).z == 1.0f);
static_assert(conjugate(Quat{1, 2, 3, 4}).x == -1.0f);

TEST_SUITE("core/quat") {
TEST_CASE("Quat defaults to the identity rotation")
{
    const Quat q;
    CHECK(sameComponents(q, Quat{0, 0, 0, 1}));
}

TEST_CASE("conjugate negates the vector part and keeps w")
{
    CHECK(sameComponents(conjugate(Quat{1, 2, 3, 4}), Quat{-1, -2, -3, 4}));
    CHECK(sameComponents(conjugate(conjugate(Quat{1, 2, 3, 4})), Quat{1, 2, 3, 4}));
}

TEST_CASE("the identity is neutral for the Hamilton product")
{
    const Quat q{0.5f, -1.5f, 2.0f, 3.0f};
    CHECK(sameComponents(Quat{} * q, q));
    CHECK(sameComponents(q * Quat{}, q));
}

TEST_CASE("the Hamilton product obeys the quaternion unit rules")
{
    CHECK(sameComponents(kI * kJ, kK));
    CHECK(sameComponents(kJ * kK, kI));
    CHECK(sameComponents(kK * kI, kJ));
    // ...and is not commutative: swapping the factors negates the result.
    CHECK(sameComponents(kJ * kI, Quat{0, 0, -1, 0}));
    CHECK(sameComponents(kI * kI, Quat{0, 0, 0, -1}));
}

TEST_CASE("a unit quaternion times its conjugate is the identity")
{
    const Quat q = normalized(Quat{1, 2, 3, 4});
    CHECK(nearlyEqual(q * conjugate(q), Quat{}, 1e-6f));
    CHECK(nearlyEqual(conjugate(q) * q, Quat{}, 1e-6f));
}

TEST_CASE("rotating {1,0,0} by 90 degrees about +Y gives {0,0,-1}")
{
    const Vec3 r = rotate(Quat{0, 0.70710678f, 0, 0.70710678f}, Vec3{1, 0, 0});
    CAPTURE(r); // shown only if the check fails
    CHECK(nearlyEqual(r, Vec3{0, 0, -1}, 1e-6f));
}

TEST_CASE("rotation is right-handed about each axis")
{
    // Counter-clockwise when looking down the axis towards the origin.
    const Vec3 aboutX = rotate(kQuarterTurnX, Vec3{0, 1, 0});
    const Vec3 aboutY = rotate(kQuarterTurnY, Vec3{0, 0, 1});
    const Vec3 aboutZ = rotate(kQuarterTurnZ, Vec3{1, 0, 0});
    CAPTURE(aboutX);
    CAPTURE(aboutY);
    CAPTURE(aboutZ);
    CHECK(nearlyEqual(aboutX, Vec3{0, 0, 1}, 1e-6f));
    CHECK(nearlyEqual(aboutY, Vec3{1, 0, 0}, 1e-6f));
    CHECK(nearlyEqual(aboutZ, Vec3{0, 1, 0}, 1e-6f));
}

TEST_CASE("the rotation axis itself is unchanged")
{
    CHECK(nearlyEqual(rotate(kQuarterTurnX, Vec3{1, 0, 0}), Vec3{1, 0, 0}, 1e-6f));
    CHECK(nearlyEqual(rotate(kQuarterTurnY, Vec3{0, 1, 0}), Vec3{0, 1, 0}, 1e-6f));
    CHECK(nearlyEqual(rotate(kQuarterTurnZ, Vec3{0, 0, 1}), Vec3{0, 0, 1}, 1e-6f));
}

TEST_CASE("rotate by the identity leaves the vector untouched")
{
    const Vec3 v{1.25f, -2.5f, 3.75f};
    CHECK(rotate(Quat{}, v) == v);
}

TEST_CASE("a half turn is exact")
{
    CHECK(rotate(Quat{0, 1, 0, 0}, Vec3{1, 2, 3}) == Vec3{-1, 2, -3});
    CHECK(rotate(Quat{1, 0, 0, 0}, Vec3{1, 2, 3}) == Vec3{1, -2, -3});
    CHECK(rotate(Quat{0, 0, 1, 0}, Vec3{1, 2, 3}) == Vec3{-1, -2, 3});
}

TEST_CASE("rotate keeps the length and is undone by the conjugate")
{
    const Quat q = normalized(Quat{1, -2, 3, 4});
    const Vec3 v{3, -4, 12};
    const Vec3 r = rotate(q, v);
    CHECK(nearlyEqual(length(r), 13.0f, 1e-5f));
    CHECK(nearlyEqual(rotate(conjugate(q), r), v, 1e-5f));
}

TEST_CASE("a * b applies b first, then a")
{
    // A quarter turn about X then one about Y differs from the other order, so a swapped product
    // cannot pass both checks. For v = {1,0,0}:
    //   X then Y: {1,0,0} -> {1,0,0} -> {0,0,-1}
    //   Y then X: {1,0,0} -> {0,0,-1} -> {0,1,0}
    const Vec3 v{1, 0, 0};
    const Vec3 xThenY = rotate(kQuarterTurnY * kQuarterTurnX, v);
    const Vec3 yThenX = rotate(kQuarterTurnX * kQuarterTurnY, v);
    CAPTURE(xThenY);
    CAPTURE(yThenX);
    CHECK(nearlyEqual(xThenY, Vec3{0, 0, -1}, 1e-6f));
    CHECK(nearlyEqual(yThenX, Vec3{0, 1, 0}, 1e-6f));
    // The same statement in general form: rotating by a product is rotating step by step.
    CHECK(nearlyEqual(xThenY, rotate(kQuarterTurnY, rotate(kQuarterTurnX, v)), 1e-6f));
    CHECK(nearlyEqual(yThenX, rotate(kQuarterTurnX, rotate(kQuarterTurnY, v)), 1e-6f));
}

TEST_CASE("normalized gives a unit quaternion with the same orientation")
{
    const Quat q = normalized(Quat{1, 2, 3, 4});
    CHECK(nearlyEqual(norm(q), 1.0f, 1e-6f));
    // Same direction in 4D: the components keep their ratios.
    CHECK(nearlyEqual(q.y, 2.0f * q.x, 1e-6f));
    CHECK(nearlyEqual(q.z, 3.0f * q.x, 1e-6f));
    CHECK(nearlyEqual(q.w, 4.0f * q.x, 1e-6f));
}

TEST_CASE("normalized leaves a unit quaternion alone")
{
    CHECK(nearlyEqual(normalized(kQuarterTurnY), kQuarterTurnY, 1e-7f));
    CHECK(sameComponents(normalized(Quat{}), Quat{}));
}

TEST_CASE("normalized of Quat{0,0,0,0} is the identity, not NaN")
{
    const Quat q = normalized(Quat{0, 0, 0, 0});
    CHECK(sameComponents(q, Quat{0, 0, 0, 1}));
    CHECK_FALSE(hasNaN(q));
}

TEST_CASE("normalized of a quaternion without a usable norm is the identity")
{
    // NaN, infinity, overflow of the squared norm, and underflow of it to zero (as for Vec3).
    CHECK(sameComponents(normalized(Quat{kNaN, 0, 0, 1}), Quat{}));
    CHECK(sameComponents(normalized(Quat{0, 0, kInf, 0}), Quat{}));
    CHECK(sameComponents(normalized(Quat{1e30f, 1e30f, 0, 0}), Quat{}));
    CHECK(sameComponents(normalized(Quat{0, 0, 0, 1e-30f}), Quat{}));
}

TEST_CASE("rotate propagates NaN instead of hiding it")
{
    CHECK(hasNaN(rotate(Quat{}, Vec3{kNaN, 0, 0})));
    CHECK(hasNaN(rotate(Quat{kNaN, 0, 0, 1}, Vec3{1, 0, 0})));
    CHECK(hasNaN(rotate(Quat{0, 0, 0, kNaN}, Vec3{1, 0, 0})));
    CHECK(hasNaN(Quat{kNaN, 0, 0, 1} * Quat{}));
    CHECK(hasNaN(conjugate(Quat{kNaN, 0, 0, 1})));
}
} // TEST_SUITE("core/quat")
