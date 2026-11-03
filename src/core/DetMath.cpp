// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-FileCopyrightText: 2021 Jorrit Rouwe
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT
//
// Origin of sinCos, acos and atan2: Jolt Physics v5.6.0 (MIT, Jorrit Rouwe), Jolt/Math/Vec4.inl, the functions
// Vec4::SinCos, ASin, ACos, ATan and sATan2, which are themselves based on sinf.c, asinf.c and atanf.c of the Cephes
// library by Stephen L. Moshier (http://www.moshier.net/). The range reductions and every polynomial coefficient are
// Jolt's, and so is the order of the arithmetic, which is what fixes the bits.
//
// What changed from Jolt:
//  - One value at a time instead of four lanes, so the lane selects are branches.
//  - atan2(0, 0) is +0, where Jolt's gives NaN (0/0).
//  - NaN, infinities and huge arguments are handled before anything is converted to an integer. Jolt converts the
//    quadrant count with _mm_cvttps_epi32, which is defined for every input, but the same conversion written as a
//    static_cast in scalar C++ is undefined behaviour out of range. Every NaN result is one fixed quiet NaN.
//  - Jolt's ASin takes min(|x|, 1) with _mm_min_ps, which answers 1 for a NaN; NaN is answered with NaN here.
//  - ATan is cut down to [0, 1], the only range atan2 uses it in; Cephes' second reduction (above tan(3 pi / 8)) is
//    never reached from there, so it is not carried over.
//
// exp is not from Jolt, which has none: it is a Cody-Waite reduction and a Taylor polynomial, written for this project.
//
// Only + - * / sqrt, comparisons and integer operations are used, and the order of every expression is fixed: with
// -ffp-contract=off the compiler may not fuse or reorder them, so the bits do not depend on the compiler or the CPU.
#include "core/DetMath.hpp"

#include "core/MathUtil.hpp"

#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>

namespace kr::core::det {

namespace {

constexpr float kQuietNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInfinity = std::numeric_limits<float>::infinity();
constexpr float kHalfPi = 0.5f * kPi;
constexpr uint32_t kSignBit = 0x80000000u;

static_assert(std::bit_cast<uint32_t>(kQuietNaN) == 0x7FC00000u, "the header promises this NaN");

uint32_t bitsOf(float v)
{
    return std::bit_cast<uint32_t>(v);
}

float fromBits(uint32_t bits)
{
    return std::bit_cast<float>(bits);
}

// 2^e for e in [-126, 127], made from the exponent field alone.
float powerOfTwo(int e)
{
    return fromBits(static_cast<uint32_t>(e + 127) << 23u);
}

// The largest argument sinCos accepts must give a quadrant count below 2^16, or the first product of its reduction
// would no longer be exact (see the comment there). This is the same expression as in sinCos, in the same precision, so
// it is the very count sinCos computes; the count grows with the argument, so no smaller argument can exceed it.
static_assert(0.6366197723675814f * kSinCosMaxArg + 0.5f < 65536.0f);

// atan(t) for t in [0, 1], which is all atan2 asks for: it always divides the smaller of |y| and |x| by the larger.
float atanUnit(float t)
{
    // Above tan(pi / 8), atan(t) = pi / 4 + atan((t - 1) / (t + 1)), which brings the polynomial's argument down to
    // [-0.29, 0.41] where its error is smallest.
    float base = 0.0f;
    if (t > 0.4142135623730950f) {
        t = (t - 1.0f) / (t + 1.0f);
        base = 0.25f * kPi;
    }
    const float t2 = t * t;
    const float poly = ((8.05374449538e-2f * t2 - 1.38776856032e-1f) * t2 + 1.99777106478e-1f) * t2 - 3.33329491539e-1f;
    return base + (poly * t2 * t + t);
}

} // namespace

void sinCos(float x, float& s, float& c)
{
    // sin is odd and cos is even, so work on |x| and put the sign back on sin at the end. The sign comes from the bits,
    // which keeps the sign of a zero.
    const uint32_t sinSign = bitsOf(x) & kSignBit;
    float a = fromBits(bitsOf(x) ^ sinSign);

    // Written so that a NaN fails it too. Past this, the quadrant count below would not be exact, and for a NaN, an
    // infinity or a huge value converting it to an integer is undefined behaviour.
    if (!(a <= kSinCosMaxArg)) {
        s = kQuietNaN;
        c = kQuietNaN;
        return;
    }

    // a / (pi / 2) rounded to the nearest whole number is the nearest quadrant: adding a half and truncating does that
    // for a >= 0, and needs no call into the C library (std::lround is one). Here a is in [0, kSinCosMaxArg], so the
    // count is in [0, 65535] and the conversion is defined.
    const auto quadrant = static_cast<uint32_t>(0.6366197723675814f * a + 0.5f);

    // Makes a relative to that quadrant, a - quadrant * (pi / 2), which lands in [-pi / 4, pi / 4]. pi / 2 is used in
    // three pieces (a Cody-Waite reduction), because one multiplication by a rounded pi / 2 would lose most of the
    // significant bits of the difference when a is large:
    //  - 1.5703125 is pi / 2 with its lowest 16 mantissa bits removed (0x3fc90000), so that multiplying it by a
    //    quadrant count below 2^16 is exact, and so is the subtraction from a.
    //  - 0.0004837512969970703125 is pi / 2 - 1.5703125 (0x39fdaa22) with its lowest 12 bits removed (0x39fda000). Its
    //    product is exact for counts below 2^13 and rounds above that, which is why the error grows from 8e-8 to
    //    1e-6 as a approaches kSinCosMaxArg.
    //  - 7.549789948768648e-8 is what remains of pi / 2 after those two.
    // See https://stackoverflow.com/questions/42455143/sine-cosine-modular-extended-precision-arithmetic
    const auto quadrantF = static_cast<float>(quadrant);
    a = ((a - quadrantF * 1.5703125f) - quadrantF * 0.0004837512969970703125f) - quadrantF * 7.549789948768648e-8f;

    const float a2 = a * a;

    // cos(a) = 1 - a^2 / 2! + a^4 / 4! - a^6 / 6! + a^8 / 8!
    const float taylorCos =
        ((2.443315711809948e-5f * a2 - 1.388731625493765e-3f) * a2 + 4.166664568298827e-2f) * a2 * a2 - 0.5f * a2 +
        1.0f;
    // sin(a) = a - a^3 / 3! + a^5 / 5! - a^7 / 7!
    const float taylorSin = ((-1.9515295891e-4f * a2 + 8.3321608736e-3f) * a2 - 1.6666654611e-1f) * a2 * a + a;

    // Since cos(x) = sin(x - pi / 2), the Taylor series that is used and its sign follow from the quadrant, so that the
    // series is always evaluated near zero. With a' the reduced argument and the quadrant counted from 0:
    //
    //   quadrant mod 4   sin(x)     cos(x)
    //   0                sin(a')    cos(a')
    //   1                cos(a')   -sin(a')
    //   2               -sin(a')   -cos(a')
    //   3               -cos(a')    sin(a')
    //
    // Bit 0 of the quadrant swaps the two series, and bit 1 flips the sign of sin; cos is flipped by bit 0 xor bit 1.
    const bool swapped = (quadrant & 1u) != 0;
    const uint32_t bit1Sign = (quadrant & 2u) << 30u;
    const uint32_t cosSign = (swapped ? kSignBit : 0u) ^ bit1Sign;
    s = fromBits(bitsOf(swapped ? taylorCos : taylorSin) ^ sinSign ^ bit1Sign);
    c = fromBits(bitsOf(swapped ? taylorSin : taylorCos) ^ cosSign);
}

float sin(float x)
{
    float s = 0.0f;
    float c = 0.0f;
    sinCos(x, s, c);
    return s;
}

float cos(float x)
{
    float s = 0.0f;
    float c = 0.0f;
    sinCos(x, s, c);
    return c;
}

float atan2(float y, float x)
{
    // The cases with no finite answer, or none that Jolt's arithmetic would give, are settled first. Without them
    // 0/0 and inf/inf below would produce a NaN whose sign and payload depend on the signs of the arguments.
    if (std::isnan(y) || std::isnan(x) || (std::isinf(y) && std::isinf(x))) {
        return kQuietNaN;
    }
    // A comparison reads a denormal as 0 when DAZ is on, so a denormal pair is caught here too and never reaches 0/0.
    if (y == 0.0f && x == 0.0f) {
        return 0.0f;
    }

    // Work on |y| and |x| in the first quadrant and put the signs back at the end, as Jolt does.
    const uint32_t ySign = bitsOf(y) & kSignBit;
    const uint32_t xSign = bitsOf(x) & kSignBit;
    const float yAbs = fromBits(bitsOf(y) ^ ySign);
    const float xAbs = fromBits(bitsOf(x) ^ xSign);

    // The smaller over the larger, so the quotient is in [0, 1] and the denominator is never 0 (that needs both to be
    // 0, which is out above). An infinity gives a quotient of 0.
    const bool xIsNumerator = xAbs < yAbs;
    const float numerator = xIsNumerator ? xAbs : yAbs;
    const float denominator = xIsNumerator ? yAbs : xAbs;
    float angle = atanUnit(numerator / denominator);

    // If x / y was computed, the angle is from the y axis, so the one from the x axis is what is left of pi / 2. This
    // is right because the angle is known to be positive here.
    if (xIsNumerator) {
        angle = kHalfPi - angle;
    }

    // Now the quadrant. With the angle a above, in the first quadrant:
    //   x > 0, y > 0:  a         x < 0, y > 0:  pi - a
    //   x > 0, y < 0: -a         x < 0, y < 0:  a - pi
    // which is (a - pi if x < 0, else a), then negated when the signs of y and x differ. Flipping the sign bit negates
    // exactly, and a - pi is exactly the negative of pi - a, so atan2(-y, x) is exactly -atan2(y, x).
    if (xSign != 0) {
        angle -= kPi;
    }
    return fromBits(bitsOf(angle) ^ xSign ^ ySign);
}

float acos(float x)
{
    if (std::isnan(x)) {
        return kQuietNaN;
    }

    // acos(x) = pi / 2 - asin(x), which is "not the most accurate, but simple" (Jolt's own words) and still within
    // 3.3e-7 of the true angle. asin is odd, so work on |x| and put the sign back. Clamp to 1 first: a dot product of
    // unit vectors is often a little over, and sqrt below must not see a negative number.
    const uint32_t sign = bitsOf(x) & kSignBit;
    float a = fromBits(bitsOf(x) ^ sign);
    a = a < 1.0f ? a : 1.0f;

    // Up to 0.5 the polynomial is used on x directly. Above it, asin(x) = pi / 2 - 2 asin(sqrt((1 - x) / 2)), which
    // brings the polynomial's argument back under 0.5, where it is accurate.
    const bool large = a > 0.5f;
    const float z = large ? 0.5f * (1.0f - a) : a * a;
    const float t = large ? std::sqrt(z) : a;
    const float poly = (((4.2163199048e-2f * z + 2.4181311049e-2f) * z + 4.5470025998e-2f) * z + 7.4953002686e-2f) * z +
                       1.6666752422e-1f;
    float arcSine = poly * z * t + t;
    if (large) {
        arcSine = kHalfPi - (arcSine + arcSine);
    }
    return kHalfPi - fromBits(bitsOf(arcSine) ^ sign);
}

float exp(float x)
{
    // The polynomial below is for this range only. 88.7 and -87.3 are inside the range of a float result (the largest
    // float is e^88.7228, the smallest normal one e^-87.3365), so that no result is denormal and none is nearly so.
    // NaN fails both comparisons and is turned away first.
    constexpr float kMax = 88.7f;
    constexpr float kMin = -87.3f;
    if (std::isnan(x)) {
        return kQuietNaN;
    }
    if (x > kMax) {
        return kInfinity;
    }
    if (x < kMin) {
        return 0.0f;
    }

    // e^x = 2^k * e^r with x = k ln2 + r and k the nearest whole number to x / ln2, so |r| <= ln2 / 2 and the Taylor
    // polynomial is accurate. Here |x * log2(e)| < 129, so the conversion to int is defined (and rounds half away from
    // zero, which does not matter: r merely comes out a hair over ln2 / 2 for a half-way x).
    const float scaled = x * 1.44269504088896341f;
    const int k = static_cast<int>(scaled < 0.0f ? scaled - 0.5f : scaled + 0.5f);

    // Cody-Waite again: ln2 in two pieces, the high one with its lowest 9 mantissa bits cleared (0x3f317200), so that
    // k * kLn2Hi is exact for every |k| < 512 and the subtraction from x loses nothing; the low one carries the rest.
    constexpr float kLn2Hi = 0.693145751953125f;
    constexpr float kLn2Lo = 1.428606765330187045e-06f;
    const auto kF = static_cast<float>(k);
    const float r = (x - kF * kLn2Hi) - kF * kLn2Lo;

    // e^r to degree 6: 1 + r + r^2 / 2! + ... + r^6 / 6!, evaluated by Horner's rule. On |r| <= ln2 / 2 the first term
    // left out is under 1.2e-7.
    float p = 1.0f / 720.0f;
    p = p * r + 1.0f / 120.0f;
    p = p * r + 1.0f / 24.0f;
    p = p * r + 1.0f / 6.0f;
    p = p * r + 0.5f;
    p = p * r + 1.0f;
    p = p * r + 1.0f;

    // p * 2^k. At the top of the domain k is 128, and 2^128 is not a float, so the power is applied in two halves, each
    // of which is. Both steps are exact: the result is a normal float (see above), and so is the partial product. (This
    // is std::ldexp without a call into the C library.)
    const int half = k / 2;
    return p * powerOfTwo(half) * powerOfTwo(k - half);
}

} // namespace kr::core::det
