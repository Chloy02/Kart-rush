// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/MathUtil.hpp"

#include "support/MathTestSupport.hpp"

#include <cmath>
#include <doctest/doctest.h>
#include <initializer_list>

using namespace kr::core;
using namespace kr::test;

// Compile-time checks: if a function loses its constexpr, the build stops here.
static_assert(clamp(5.0f, 0.0f, 10.0f) == 5.0f);
static_assert(lerp(0.0f, 10.0f, 0.5f) == 5.0f);
static_assert(kHalfPi == 0.5f * kPi);
static_assert(kTwoPi == 2.0f * kPi);

TEST_SUITE("core/mathutil") {
TEST_CASE("kPi is pi to float precision and kTwoPi is twice it")
{
    // The nearest float to pi is within half an ulp (6e-8 at this magnitude) of it.
    CHECK(std::fabs(static_cast<double>(kPi) - 3.14159265358979323846) < 1e-7);
    CHECK(kTwoPi == 2.0f * kPi);
    CHECK(std::fabs(static_cast<double>(kTwoPi) - 6.28318530717958647692) < 2e-7);
}

TEST_CASE("kHalfPi is half of kPi, and so is pi / 2 to float precision")
{
    // Halving is exact, so the value is the same one det::atan2 and det::acos have always used.
    CHECK(kHalfPi == 0.5f * kPi);
    CHECK(std::fabs(static_cast<double>(kHalfPi) - 1.57079632679489661923) < 1e-7);
}

TEST_CASE("clamp limits a value to [lo, hi]")
{
    CHECK(clamp(5.0f, 0.0f, 10.0f) == 5.0f);
    CHECK(clamp(-1.0f, 0.0f, 10.0f) == 0.0f);
    CHECK(clamp(11.0f, 0.0f, 10.0f) == 10.0f);
    CHECK(clamp(-5.0f, -2.0f, -1.0f) == -2.0f);
}

TEST_CASE("clamp keeps the bounds themselves, and a collapsed range gives that bound")
{
    CHECK(clamp(0.0f, 0.0f, 10.0f) == 0.0f);
    CHECK(clamp(10.0f, 0.0f, 10.0f) == 10.0f);
    CHECK(clamp(3.0f, 4.0f, 4.0f) == 4.0f);
    CHECK(clamp(5.0f, 4.0f, 4.0f) == 4.0f);
}

TEST_CASE("clamp passes NaN through rather than turning it into a bound")
{
    // det::acos clamps its argument; a NaN must stay a NaN there, not become acos(-1).
    CHECK(std::isnan(clamp(kNaN, -1.0f, 1.0f)));
}

TEST_CASE("clamp handles infinities")
{
    CHECK(clamp(kInf, 0.0f, 1.0f) == 1.0f);
    CHECK(clamp(-kInf, 0.0f, 1.0f) == 0.0f);
}

TEST_CASE("lerp interpolates linearly")
{
    CHECK(lerp(0.0f, 10.0f, 0.5f) == 5.0f);
    CHECK(lerp(2.0f, 4.0f, 0.25f) == 2.5f);
    CHECK(lerp(10.0f, 0.0f, 0.25f) == 7.5f);
    CHECK(lerp(-4.0f, 4.0f, 0.5f) == 0.0f);
}

TEST_CASE("lerp is exact at t = 0, and for a constant range")
{
    CHECK(lerp(0.1f, 0.7f, 0.0f) == 0.1f);
    CHECK(lerp(2.0f, 4.0f, 1.0f) == 4.0f);
    for (const float t : {0.0f, 0.1f, 0.3f, 0.77f, 1.0f}) {
        CHECK(lerp(0.1f, 0.1f, t) == 0.1f);
    }
}

TEST_CASE("lerp does not clamp t, so it extrapolates")
{
    CHECK(lerp(0.0f, 10.0f, 2.0f) == 20.0f);
    CHECK(lerp(0.0f, 10.0f, -1.0f) == -10.0f);
}

TEST_CASE("lerp propagates NaN")
{
    CHECK(std::isnan(lerp(0.0f, 1.0f, kNaN)));
    CHECK(std::isnan(lerp(kNaN, 1.0f, 0.5f)));
}
} // TEST_SUITE("core/mathutil")
