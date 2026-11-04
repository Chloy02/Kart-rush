// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The simulation's sine, cosine, arc cosine, two-argument arc tangent and exponential. The simulation never calls the
// C library's versions: glibc, the Windows runtime and mingw-w64 each round them differently, glibc even picks an FMA
// variant at run time, and one differing bit in a kart's heading puts every peer out of step (ADR-002). These use only
// + - * / sqrt, comparisons and integer operations, which IEEE 754 defines exactly, so one input gives the same bits
// on every platform we build for (a golden hash in the tests checks Linux and Windows), provided the code is built
// with -ffp-contract=off (kr_core is) and runs in the state of FpEnv.hpp (denormals flushed). Tests may compare them
// with std:: in long double.
//
// Every function is defined for every float and never invokes undefined behaviour, whatever the input. A NaN in gives
// the quiet NaN 0x7FC00000 out, so that even a NaN result is the same bits everywhere.
#pragma once

namespace kr::core::det {

// The largest |x| that sin, cos and sinCos accept. They split x into whole quadrants of pi/2 plus a remainder, which
// is sound only while the quadrant count stays below 2^16 (see DetMath.cpp): 65535.5 * (pi / 2) is about 102942.9, and
// this is the last whole number under it.
inline constexpr float kSinCosMaxArg = 102942.0f;

// Sine and cosine of x radians, to within 2e-6 of the true value for every |x| up to kSinCosMaxArg. Measured at worst:
// 8e-8 on [-pi, pi], growing to 1e-6 at the limit, because the remainder after the reduction is less exact the more
// quadrants were taken off. Beyond +-kSinCosMaxArg, and for +-infinity, all three return NaN: a wrong angle would pass
// unnoticed, a NaN would not. sin(-0) is -0, as std::sin gives. sin and cos return exactly the two outputs of sinCos
// for the same x, bit for bit; sinCos does the range reduction once, so prefer it when both are needed.
[[nodiscard]] float sin(float x);
[[nodiscard]] float cos(float x);
void sinCos(float x, float& s, float& c);

// The angle in [-pi, pi] of the point (x, y), counter-clockwise from the +x axis, to within 2e-6 radians (measured at
// worst: 3e-7); pi is kr::core::kPi. As std::atan2, apart from these cases:
//  - atan2(+-0, +-0) is +0 for all four sign combinations. std::atan2 gives +-0 or +-pi by the signs, which would make
//    the heading of a stationary kart depend on the sign of a zero.
//  - NaN in either argument gives NaN, and so do two infinities (indeterminate, and std::atan2 gives pi/4 there).
//    One infinity is the limit, as in std::atan2: atan2(inf, 1) is pi/2 and atan2(1, inf) is 0.
[[nodiscard]] float atan2(float y, float x);

// The angle in [0, pi] whose cosine is x, to within 2e-6 radians (measured at worst: 3.3e-7). x is clamped to [-1, 1]
// first, because a dot product of unit vectors is often a little over 1: acos(1.5) is 0, acos(-1.5) is pi, and so for
// +-infinity. NaN gives NaN.
[[nodiscard]] float acos(float x);

// e^x, to a relative error of 2e-6 (measured at worst: 2.6e-7), for x in [-87.3, 88.7]. Beyond that range the result
// is +infinity above 88.7 (a float overflows at 88.72, so only the last 0.02 is given up) and +0 below -87.3 (the
// smallest normal float is e^-87.34, and the simulation flushes denormals to zero anyway), so a result is never a
// denormal. +infinity gives +infinity, -infinity gives +0 and NaN gives NaN.
[[nodiscard]] float exp(float x);

} // namespace kr::core::det
