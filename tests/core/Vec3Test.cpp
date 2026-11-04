// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Vec3.hpp"

#include "support/MathTestSupport.hpp"

#include <cmath>
#include <doctest/doctest.h>

using namespace kr::core;
using namespace kr::test;

// Compile-time checks: if a function loses its constexpr, the build stops here.
static_assert(dot(Vec3{1, 2, 3}, Vec3{4, 5, 6}) == 32.0f);
static_assert(cross(Vec3{1, 0, 0}, Vec3{0, 1, 0}) == Vec3{0, 0, 1});
static_assert(lengthSq(Vec3{1, 2, 2}) == 9.0f);
static_assert(Vec3{1, 2, 3} + Vec3{1, 1, 1} == Vec3{2, 3, 4});
static_assert(Vec3{} == Vec3{0, 0, 0});

namespace {

constexpr Vec3 compoundAtCompileTime()
{
    Vec3 v{1, 2, 3};
    v += Vec3{1, 1, 1};
    v -= Vec3{0, 1, 2};
    v *= 2.0f;
    v /= 4.0f;
    return v;
}

} // namespace

static_assert(compoundAtCompileTime() == Vec3{1, 1, 1});

TEST_SUITE("core/vec3") {
TEST_CASE("Vec3 defaults to the zero vector")
{
    const Vec3 v;
    CHECK(v.x == 0.0f);
    CHECK(v.y == 0.0f);
    CHECK(v.z == 0.0f);
}

TEST_CASE("Vec3 arithmetic is componentwise")
{
    const Vec3 a{1, 2, 3};
    const Vec3 b{4, 5, 6};
    CHECK(a + b == Vec3{5, 7, 9});
    CHECK(b - a == Vec3{3, 3, 3});
    CHECK(-a == Vec3{-1, -2, -3});
    CHECK(a * 2.0f == Vec3{2, 4, 6});
    CHECK(2.0f * a == Vec3{2, 4, 6});
    CHECK(b / 2.0f == Vec3{2, 2.5f, 3});
}

TEST_CASE("Vec3 compound assignment gives the very bits of the binary operator")
{
    // Values that would tell a different rounding or order apart: sums and quotients that do not come out exact,
    // signed zeros, tiny and huge magnitudes (so results that overflow, underflow or go denormal) and a NaN, which
    // has to come through as it is. None of them makes a NaN out of numbers (inf - inf, 0 / 0, 0 * inf): the bits
    // of such a NaN depend on whether the compiler or the CPU worked it out, which is not what this case is about.
    const Vec3 vectors[] = {
        {0.1f, -0.2f, 0.3f},         {1.0f / 3.0f, 2.0f / 3.0f, -7.0f / 9.0f},
        {-0.0f, 0.0f, -0.0f},        {1e-30f, -1e30f, 123456.789f},
        {3.0e38f, -3.0e38f, 1e-40f}, {kNaN, 1.0f, -1.0f},
    };
    const float multipliers[] = {0.1f, -3.0f, 7.0f, 1e-20f, 1e30f, 0.0f, -0.0f, kNaN};
    const float divisors[] = {0.1f, -3.0f, 7.0f, 1e-20f, 1e30f, kNaN}; // not zero: 0 / 0 is a NaN made of numbers

    for (const Vec3 a : vectors) {
        for (const Vec3 b : vectors) {
            INFO("a = " << a << ", b = " << b);
            Vec3 sum = a;
            sum += b;
            CHECK(sameBits(sum, a + b));
            Vec3 difference = a;
            difference -= b;
            CHECK(sameBits(difference, a - b));
        }
        for (const float s : multipliers) {
            INFO("a = " << a << ", s = " << s);
            Vec3 scaled = a;
            scaled *= s;
            CHECK(sameBits(scaled, a * s));
        }
        for (const float s : divisors) {
            INFO("a = " << a << ", s = " << s);
            Vec3 divided = a;
            divided /= s;
            CHECK(sameBits(divided, a / s));
        }
    }
}

TEST_CASE("Vec3 compound assignment returns its left operand, so it chains")
{
    Vec3 v{1, 2, 3};
    CHECK(&(v += Vec3{1, 1, 1}) == &v);
    CHECK(&(v -= Vec3{0, 1, 2}) == &v);
    CHECK(&(v *= 2.0f) == &v);
    CHECK(&(v /= 4.0f) == &v);
    CHECK(v == Vec3{1, 1, 1});

    ((v += Vec3{2, 2, 2}) *= 2.0f) -= Vec3{1, 1, 1};
    CHECK(v == Vec3{5, 5, 5});
}

TEST_CASE("Vec3 equality compares every component")
{
    const Vec3 a{1, 2, 3};
    CHECK(a == Vec3{1, 2, 3});
    CHECK_FALSE(a != Vec3{1, 2, 3});
    CHECK(a != Vec3{0, 2, 3});
    CHECK(a != Vec3{1, 0, 3});
    CHECK(a != Vec3{1, 2, 0});
    CHECK_FALSE(a == Vec3{1, 2, 0});
}

TEST_CASE("Vec3 equality follows IEEE rules")
{
    CHECK(Vec3{-0.0f, 0, 0} == Vec3{});
    CHECK(Vec3{kNaN, 0, 0} != Vec3{kNaN, 0, 0});
}

TEST_CASE("dot of {1,2,3} and {4,5,6} is 32")
{
    CHECK(dot(Vec3{1, 2, 3}, Vec3{4, 5, 6}) == 32.0f);
    CHECK(dot(Vec3{4, 5, 6}, Vec3{1, 2, 3}) == 32.0f);
}

TEST_CASE("dot of perpendicular vectors is zero, and dot with itself is lengthSq")
{
    CHECK(dot(Vec3{1, 0, 0}, Vec3{0, 1, 0}) == 0.0f);
    CHECK(dot(Vec3{1, 2, 3}, Vec3{1, 2, 3}) == lengthSq(Vec3{1, 2, 3}));
}

TEST_CASE("cross of the x and y axes is the z axis")
{
    CHECK(cross(Vec3{1, 0, 0}, Vec3{0, 1, 0}) == Vec3{0, 0, 1});
}

TEST_CASE("cross is right-handed and anti-commutative")
{
    CHECK(cross(Vec3{0, 1, 0}, Vec3{0, 0, 1}) == Vec3{1, 0, 0});
    CHECK(cross(Vec3{0, 0, 1}, Vec3{1, 0, 0}) == Vec3{0, 1, 0});
    CHECK(cross(Vec3{0, 1, 0}, Vec3{1, 0, 0}) == Vec3{0, 0, -1});

    const Vec3 a{1, 2, 3};
    const Vec3 b{4, 5, 6};
    CHECK(cross(a, b) == -cross(b, a));
    CHECK(cross(a, a) == Vec3{});
}

TEST_CASE("cross is perpendicular to both of its inputs")
{
    const Vec3 a{1, 2, 3};
    const Vec3 b{4, 5, 6};
    const Vec3 c = cross(a, b);
    CHECK(c == Vec3{-3, 6, -3});
    CHECK(dot(c, a) == 0.0f);
    CHECK(dot(c, b) == 0.0f);
}

TEST_CASE("length of {3,4,0} is 5")
{
    CHECK(length(Vec3{3, 4, 0}) == 5.0f);
}

TEST_CASE("length and lengthSq agree")
{
    CHECK(lengthSq(Vec3{1, 2, 2}) == 9.0f);
    CHECK(length(Vec3{1, 2, 2}) == 3.0f);
    CHECK(length(Vec3{-1, -2, -2}) == 3.0f);
    CHECK(length(Vec3{}) == 0.0f);
}

TEST_CASE("normalized gives a unit vector in the same direction")
{
    const Vec3 n = normalized(Vec3{3, 4, 0});
    CAPTURE(n); // shown only if a check below fails
    CHECK(nearlyEqual(n, Vec3{0.6f, 0.8f, 0.0f}, 1e-7f));
    CHECK(nearlyEqual(length(n), 1.0f, 1e-6f));

    CHECK(normalized(Vec3{0, 0, 1000}) == Vec3{0, 0, 1});
    CHECK(normalized(Vec3{-2, 0, 0}) == Vec3{-1, 0, 0});
}

TEST_CASE("normalized of the zero vector is the zero vector, not NaN")
{
    const Vec3 n = normalized(Vec3{});
    CHECK(n == Vec3{});
    CHECK_FALSE(hasNaN(n));
}

TEST_CASE("normalized of a vector without a finite direction is the zero vector")
{
    // A NaN or infinite component, or a length that overflows float (components above roughly
    // 1e19), has no usable direction: the result is zero, never NaN or inf.
    CHECK(normalized(Vec3{kNaN, 1, 0}) == Vec3{});
    CHECK(normalized(Vec3{0, kInf, 0}) == Vec3{});
    CHECK(normalized(Vec3{-kInf, kInf, 0}) == Vec3{});
    CHECK(normalized(Vec3{1e30f, 1e30f, 0}) == Vec3{});
    // The other end: the square of 1e-30 underflows to zero (with or without flush-to-zero), so
    // the vector counts as zero; dividing by that length would be meaningless.
    CHECK(normalized(Vec3{1e-30f, 0, 0}) == Vec3{});
}

TEST_CASE("Vec3 operations propagate NaN instead of hiding it")
{
    // normalized() is the one deliberate exception (see above): it maps a non-finite length to
    // zero. Everything else lets NaN through, so a bad input stays visible downstream.
    const Vec3 bad{kNaN, 0, 0};
    const Vec3 ones{1, 1, 1};
    CHECK(std::isnan(dot(bad, ones)));
    CHECK(std::isnan(lengthSq(bad)));
    CHECK(std::isnan(length(bad)));
    CHECK(hasNaN(cross(bad, Vec3{0, 1, 0})));
    CHECK(hasNaN(bad + ones));
    CHECK(hasNaN(ones - bad));
    CHECK(hasNaN(-bad));
    CHECK(hasNaN(bad * 2.0f));
    CHECK(hasNaN(ones / kNaN));
}
} // TEST_SUITE("core/vec3")
