// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Shared by the tests of the maths and of the floating-point state (Vec3, Quat, Pose, MathUtil, DetMath,
// FpEnv): doctest printers, so that a failed CHECK shows the vector or quaternion instead of "{?}",
// comparisons with an explicit absolute tolerance (doctest::Approx is relative, which hides errors near
// zero), and the helpers that look at a float's bits. A test includes it as "support/MathTestSupport.hpp".
//
// The doctest printers for Vec3 and Quat are defined here and nowhere else: a second specialization
// would be a redefinition in one translation unit and a one-definition-rule violation across several.
//
// No TEST_CASE lives here. Each ctest test runs one file's cases (--source-file), and a case
// defined in a header would be attributed to whichever file included it.
#pragma once

#include "core/Quat.hpp"
#include "core/Vec3.hpp"

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <doctest/doctest.h>
#include <limits>

namespace doctest {

// convert() is defined inside the class, so it is implicitly inline: every test file that
// includes this header can define it without breaking the one-definition rule.
template <> struct StringMaker<kr::core::Vec3> {
    static String convert(const kr::core::Vec3& v)
    {
        char buf[96];
        std::snprintf(buf, sizeof buf, "{%.9g, %.9g, %.9g}", static_cast<double>(v.x), static_cast<double>(v.y),
                      static_cast<double>(v.z));
        return String(buf);
    }
};

template <> struct StringMaker<kr::core::Quat> {
    static String convert(const kr::core::Quat& q)
    {
        char buf[128];
        std::snprintf(buf, sizeof buf, "{x=%.9g, y=%.9g, z=%.9g, w=%.9g}", static_cast<double>(q.x),
                      static_cast<double>(q.y), static_cast<double>(q.z), static_cast<double>(q.w));
        return String(buf);
    }
};

} // namespace doctest

namespace kr::test {

inline constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
inline constexpr float kInf = std::numeric_limits<float>::infinity();

// The sign bit of a float's bit pattern.
inline constexpr uint32_t kSignBit = 0x80000000u;

// A float's bits, and back. Tests compare bit patterns where a comparison of values would hide a difference: -0
// equals +0, a NaN equals nothing, and with denormals-are-zero on a denormal equals 0.
[[nodiscard]] constexpr uint32_t bitsOf(float v) noexcept
{
    return std::bit_cast<uint32_t>(v);
}

[[nodiscard]] constexpr float fromBits(uint32_t bits) noexcept
{
    return std::bit_cast<float>(bits);
}

// |a - b| <= tol. A NaN on either side is never near anything, so it cannot pass by accident.
inline bool nearlyEqual(float a, float b, float tol)
{
    return std::fabs(a - b) <= tol;
}

inline bool nearlyEqual(core::Vec3 a, core::Vec3 b, float tol)
{
    return nearlyEqual(a.x, b.x, tol) && nearlyEqual(a.y, b.y, tol) && nearlyEqual(a.z, b.z, tol);
}

inline bool nearlyEqual(core::Quat a, core::Quat b, float tol)
{
    return nearlyEqual(a.x, b.x, tol) && nearlyEqual(a.y, b.y, tol) && nearlyEqual(a.z, b.z, tol) &&
           nearlyEqual(a.w, b.w, tol);
}

// Quat has no operator== (q and -q are the same rotation, so "equal" would mislead); tests that
// mean "the same four numbers" say so by name.
inline bool sameComponents(core::Quat a, core::Quat b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w;
}

// The same bits in every component. Stricter than Vec3's operator==: it tells -0 from +0, and one NaN from another.
[[nodiscard]] constexpr bool sameBits(core::Vec3 a, core::Vec3 b) noexcept
{
    return bitsOf(a.x) == bitsOf(b.x) && bitsOf(a.y) == bitsOf(b.y) && bitsOf(a.z) == bitsOf(b.z);
}

inline bool hasNaN(core::Vec3 v)
{
    return std::isnan(v.x) || std::isnan(v.y) || std::isnan(v.z);
}

inline bool hasNaN(core::Quat q)
{
    return std::isnan(q.x) || std::isnan(q.y) || std::isnan(q.z) || std::isnan(q.w);
}

} // namespace kr::test
