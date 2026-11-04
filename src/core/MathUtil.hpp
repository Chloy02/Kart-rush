// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Scalar helpers shared by the maths headers. Header-only, and limited to + - * / and
// comparisons, which IEEE 754 rounds exactly, so every compiler and CPU gives the same bits
// (ADR-002). Trigonometry is not here: see the det:: functions in DetMath.hpp.
#pragma once

namespace kr::core {

// Halving and doubling a float is exact, so kHalfPi and kTwoPi are also the floats nearest to
// pi / 2 and 2 pi. det::atan2 and det::acos are built on kHalfPi, so its value is part of their
// bits (the golden hashes in the tests).
inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kHalfPi = 0.5f * kPi;
inline constexpr float kTwoPi = 2.0f * kPi;

// Limits v to [lo, hi]; requires lo <= hi. A NaN v comes back as NaN (neither comparison is
// true) instead of silently becoming a bound, so "NaN in, NaN out" holds for callers that
// clamp an argument, such as det::acos.
[[nodiscard]] constexpr float clamp(float v, float lo, float hi)
{
    return v < lo ? lo : (hi < v ? hi : v);
}

// a + (b - a) * t. Exact at t = 0, and for any t when a == b; t is not clamped, so a value
// outside [0, 1] extrapolates. At t = 1 the result can be one rounding error away from b.
// Not std::lerp: the standard leaves its algorithm to the library, and the simulation needs
// the same bits on every platform.
[[nodiscard]] constexpr float lerp(float a, float b, float t)
{
    return a + (b - a) * t;
}

} // namespace kr::core
