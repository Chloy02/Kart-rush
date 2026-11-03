// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/DetMath.hpp"

#include "MathTestSupport.hpp"
#include "core/FpEnv.hpp"
#include "core/Hash.hpp"
#include "core/MathUtil.hpp"

#include <algorithm>
#include <bit>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <map>
#include <span>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#ifndef KR_FIXTURE_DIR
#error "KR_FIXTURE_DIR is set by CMakeLists.txt for kr_tests: the tests/fixtures directory itself"
#endif

using namespace kr::core;
using namespace kr::core::mathtest;

// The header says kSinCosMaxArg is the last whole number below 65535.5 quadrants of pi/2, the most the reduction can
// take. Both bounds are worked out here in double, independently of the code.
static_assert(static_cast<double>(det::kSinCosMaxArg) < 65535.5 * 1.5707963267948966);
static_assert(static_cast<double>(det::kSinCosMaxArg) + 1.0 > 65535.5 * 1.5707963267948966);

namespace {

constexpr float kHalfPi = 0.5f * kPi;
constexpr uint32_t kSignBit = 0x80000000u;

uint32_t bitsOf(float v) noexcept
{
    return std::bit_cast<uint32_t>(v);
}

float fromBits(uint32_t bits) noexcept
{
    return std::bit_cast<float>(bits);
}

// The quiet NaN 0x7FC00000, which the header promises for every NaN result.
bool isCanonicalNaN(float v)
{
    return bitsOf(v) == 0x7FC00000u;
}

// The error against an exact value held in long double, which the C library computes for the exact float argument.
double absError(float got, long double exact)
{
    return static_cast<double>(std::fabs(static_cast<long double>(got) - exact));
}

double relError(float got, long double exact)
{
    return static_cast<double>(std::fabs((static_cast<long double>(got) - exact) / exact));
}

// A maximum that a NaN cannot hide in: std::max(a, NaN) is a, so a NaN result would pass an accuracy check.
double worse(double current, double error)
{
    return std::isnan(error) || std::isnan(current) ? std::numeric_limits<double>::quiet_NaN()
                                                    : std::max(current, error);
}

// The golden grids. Each input is worked out in double and rounded once to float, so the grid does not depend on how
// a platform evaluates float expressions.
constexpr int kTrigCount = 4001; // x_i = -100 + i * 0.05, for sin and cos; exp uses x_i / 5
constexpr int kAcosCount = 2001; // -1 + i * 0.001
constexpr int kAtan2Side = 201;  // y and x each -2 + i * 0.02

float trigInput(int i)
{
    return static_cast<float>(-100.0 + i * 0.05);
}

float expInput(int i)
{
    return static_cast<float>((-100.0 + i * 0.05) / 5.0);
}

float acosInput(int i)
{
    return static_cast<float>(-1.0 + i * 0.001);
}

float atan2Coordinate(int i)
{
    return static_cast<float>(-2.0 + i * 0.02);
}

} // namespace

// ---------------------------------------------------------------------------------------------------------------
// Accuracy, against the C library's answer in long double
// ---------------------------------------------------------------------------------------------------------------

TEST_CASE("sin and cos are within 2e-6 of the exact values on [-pi, pi]")
{
    constexpr int kSamples = 10000;
    constexpr double kPiD = 3.14159265358979323846;
    double worstSin = 0.0;
    double worstCos = 0.0;
    for (int i = 0; i < kSamples; ++i) {
        const auto x = static_cast<float>(-kPiD + 2.0 * kPiD * i / (kSamples - 1));
        const long double exactArgument = x;
        worstSin = worse(worstSin, absError(det::sin(x), std::sin(exactArgument)));
        worstCos = worse(worstCos, absError(det::cos(x), std::cos(exactArgument)));
    }
    CHECK(worstSin <= 2e-6);
    CHECK(worstCos <= 2e-6);
}

TEST_CASE("sin and cos are within 2e-6 of the exact values for every |x| up to the reduction limit")
{
    double worstSin = 0.0;
    double worstCos = 0.0;
    const auto probe = [&](float x) {
        const long double exactArgument = x;
        worstSin = worse(worstSin, absError(det::sin(x), std::sin(exactArgument)));
        worstCos = worse(worstCos, absError(det::cos(x), std::cos(exactArgument)));
    };

    // Across [-1e5, 1e5], where the reduction subtracts up to 63662 quadrants...
    constexpr int kSamples = 10000;
    for (int i = 0; i < kSamples; ++i) {
        probe(static_cast<float>(-1e5 + 2e5 * i / (kSamples - 1)));
    }
    // ...and the 2,000 floats just below the limit, on both sides of zero, where the count is closest to 2^16.
    float x = det::kSinCosMaxArg;
    for (int i = 0; i < 2000; ++i) {
        probe(x);
        probe(-x);
        x = std::nextafter(x, 0.0f);
    }
    // The header promises 2e-6 over this whole range; the worst measured is 9.6e-7, at the far end.
    CHECK(worstSin <= 2e-6);
    CHECK(worstCos <= 2e-6);
}

TEST_CASE("atan2 is within 2e-6 radians of the exact angle on a grid over [-2, 2] squared")
{
    double worst = 0.0;
    for (int j = 0; j < kAtan2Side; ++j) {
        for (int i = 0; i < kAtan2Side; ++i) {
            const float y = atan2Coordinate(j);
            const float x = atan2Coordinate(i);
            worst = worse(worst, absError(det::atan2(y, x),
                                          std::atan2(static_cast<long double>(y), static_cast<long double>(x))));
        }
    }
    CHECK(worst <= 2e-6);
}

TEST_CASE("atan2 stays accurate when y and x differ by many orders of magnitude")
{
    // The ratio of the smaller to the larger runs from 1 down to 1e-60, which underflows. Neither end may go wrong.
    constexpr float kMagnitudes[] = {1e-30f, 1e-20f, 1e-10f, 1e-3f, 1.0f, 1e3f, 1e10f, 1e20f, 1e30f};
    double worst = 0.0;
    for (const float magnitudeY : kMagnitudes) {
        for (const float magnitudeX : kMagnitudes) {
            for (const float signY : {1.0f, -1.0f}) {
                for (const float signX : {1.0f, -1.0f}) {
                    const float y = signY * magnitudeY;
                    const float x = signX * magnitudeX;
                    worst = worse(worst, absError(det::atan2(y, x), std::atan2(static_cast<long double>(y),
                                                                               static_cast<long double>(x))));
                }
            }
        }
    }
    CHECK(worst <= 2e-6);
}

TEST_CASE("acos is within 2e-6 of the exact angle on [-1, 1]")
{
    constexpr int kSamples = 10001;
    double worst = 0.0;
    for (int i = 0; i < kSamples; ++i) {
        const auto x = static_cast<float>(-1.0 + 2.0 * i / (kSamples - 1));
        worst = worse(worst, absError(det::acos(x), std::acos(static_cast<long double>(x))));
    }
    CHECK(worst <= 2e-6);
}

TEST_CASE("exp has a relative error below 2e-6 on [-20, 20]")
{
    constexpr int kSamples = 10001;
    double worst = 0.0;
    for (int i = 0; i < kSamples; ++i) {
        const auto x = static_cast<float>(-20.0 + 40.0 * i / (kSamples - 1));
        worst = worse(worst, relError(det::exp(x), std::exp(static_cast<long double>(x))));
    }
    CHECK(worst <= 2e-6);
}

TEST_CASE("exp keeps that accuracy over its whole domain, [-87.3, 88.7]")
{
    // The ends are where the scale 2^k reaches -126 and 128 (which is not itself a float), and where a result is
    // nearest to the smallest and the largest normal floats.
    constexpr int kSamples = 10001;
    double worst = 0.0;
    for (int i = 0; i < kSamples; ++i) {
        const auto x = static_cast<float>(-87.3 + (88.7 + 87.3) * i / (kSamples - 1));
        worst = worse(worst, relError(det::exp(x), std::exp(static_cast<long double>(x))));
    }
    CHECK(worst <= 2e-6);
}

// ---------------------------------------------------------------------------------------------------------------
// Exact values, signs and symmetries
// ---------------------------------------------------------------------------------------------------------------

TEST_CASE("sin and cos at zero, and the sign of a zero")
{
    CHECK(bitsOf(det::sin(0.0f)) == 0u);
    CHECK(bitsOf(det::sin(-0.0f)) == kSignBit); // as std::sin: the sign of a zero argument is kept
    CHECK(det::cos(0.0f) == 1.0f);
    CHECK(det::cos(-0.0f) == 1.0f);
}

TEST_CASE("sin is odd and cos is even, bit for bit")
{
    for (int i = 0; i < kTrigCount; ++i) {
        const float x = trigInput(i);
        INFO("x = " << x);
        CHECK(bitsOf(det::sin(-x)) == (bitsOf(det::sin(x)) ^ kSignBit));
        CHECK(bitsOf(det::cos(-x)) == bitsOf(det::cos(x)));
    }
}

TEST_CASE("sin and cos return exactly the two outputs of sinCos")
{
    const auto check = [](float x) {
        float s = 0.0f;
        float c = 0.0f;
        det::sinCos(x, s, c);
        INFO("x = " << x);
        CHECK(bitsOf(det::sin(x)) == bitsOf(s));
        CHECK(bitsOf(det::cos(x)) == bitsOf(c));
    };
    for (int i = 0; i < kTrigCount; ++i) {
        check(trigInput(i));
    }
    // The other paths through sinCos: zeros, the limit, beyond it, and a NaN.
    for (const float x : {0.0f, -0.0f, 1e5f, -1e5f, det::kSinCosMaxArg, 1e6f, kInf, kNaN}) {
        check(x);
    }
}

TEST_CASE("atan2 at the axes and in every quadrant")
{
    // The axes are exact: the half-pi and pi come straight from kPi, and the quotient of an axis point is 0.
    CHECK(bitsOf(det::atan2(0.0f, 1.0f)) == 0u);
    CHECK(bitsOf(det::atan2(-0.0f, 1.0f)) == kSignBit); // as std::atan2, the sign of y gives the sign of the zero
    CHECK(det::atan2(1.0f, 0.0f) == kHalfPi);
    CHECK(det::atan2(-1.0f, 0.0f) == -kHalfPi);
    CHECK(det::atan2(0.0f, -1.0f) == kPi);
    CHECK(det::atan2(-0.0f, -1.0f) == -kPi);
    CHECK(det::atan2(1.0f, -0.0f) == kHalfPi);

    CHECK(nearlyEqual(det::atan2(1.0f, 1.0f), 0.25f * kPi, 1e-6f));
    CHECK(nearlyEqual(det::atan2(1.0f, -1.0f), 0.75f * kPi, 1e-6f));
    CHECK(nearlyEqual(det::atan2(-1.0f, -1.0f), -0.75f * kPi, 1e-6f));
    CHECK(nearlyEqual(det::atan2(-1.0f, 1.0f), -0.25f * kPi, 1e-6f));
}

TEST_CASE("atan2(0, 0) is +0 whatever the signs of the zeros")
{
    // std::atan2 gives +-0 or +-pi here, and Jolt's version gives NaN (0/0): the simulation needs one answer.
    for (const float y : {0.0f, -0.0f}) {
        for (const float x : {0.0f, -0.0f}) {
            INFO("y = " << y << ", x = " << x);
            CHECK(bitsOf(det::atan2(y, x)) == 0u);
        }
    }
}

TEST_CASE("atan2 is odd in y, bit for bit")
{
    for (int j = 0; j < kAtan2Side; ++j) {
        for (int i = 0; i < kAtan2Side; ++i) {
            const float y = atan2Coordinate(j);
            const float x = atan2Coordinate(i);
            if (y == 0.0f && x == 0.0f) {
                continue; // the one point where both signs give +0
            }
            INFO("y = " << y << ", x = " << x);
            CHECK(bitsOf(det::atan2(-y, x)) == (bitsOf(det::atan2(y, x)) ^ kSignBit));
        }
    }
}

TEST_CASE("acos at its ends and at zero")
{
    CHECK(bitsOf(det::acos(1.0f)) == 0u);
    CHECK(det::acos(-1.0f) == kPi);
    CHECK(nearlyEqual(det::acos(0.0f), kHalfPi, 1e-6f));
    CHECK(nearlyEqual(det::acos(0.5f), kPi / 3.0f, 1e-6f));
}

TEST_CASE("exp(0) is exactly 1")
{
    CHECK(det::exp(0.0f) == 1.0f);
    CHECK(det::exp(-0.0f) == 1.0f);
}

// ---------------------------------------------------------------------------------------------------------------
// Degenerate input: NaN, infinities and huge values. Converting such a float to an integer is undefined behaviour in
// C++, and these are the inputs that would reach such a conversion. (GCC's -fsanitize=undefined does not report it;
// -fsanitize=float-cast-overflow does.)
// ---------------------------------------------------------------------------------------------------------------

namespace {

// Every kind of NaN the hardware can hand over: the quiet NaN, one with the sign bit set (what 0/0 gives on x86), a
// signalling one and one with a payload. The result must be the same quiet NaN whichever it was.
const float kAllNaNs[] = {kNaN, fromBits(0xFFC00000u), fromBits(0x7F800001u), fromBits(0x7FC12345u)};

// 1e6 and 3e38 are named by the task; FLT_MAX is the largest float there is.
const float kHugeValues[] = {1e6f, 3e38f, FLT_MAX};

} // namespace

TEST_CASE("sin, cos and sinCos give NaN for NaN, infinities and anything beyond the reduction limit")
{
    std::vector<float> inputs(std::begin(kAllNaNs), std::end(kAllNaNs));
    for (const float huge : kHugeValues) {
        inputs.push_back(huge);
        inputs.push_back(-huge);
    }
    inputs.push_back(kInf);
    inputs.push_back(-kInf);
    inputs.push_back(std::nextafter(det::kSinCosMaxArg, kInf));
    inputs.push_back(-std::nextafter(det::kSinCosMaxArg, kInf));

    for (const float x : inputs) {
        INFO("x = " << x << ", bits " << bitsOf(x));
        float s = 1.0f;
        float c = 1.0f;
        det::sinCos(x, s, c);
        CHECK(isCanonicalNaN(s));
        CHECK(isCanonicalNaN(c));
        CHECK(isCanonicalNaN(det::sin(x)));
        CHECK(isCanonicalNaN(det::cos(x)));
    }
}

TEST_CASE("sin and cos work right up to kSinCosMaxArg")
{
    for (const float x : {det::kSinCosMaxArg, -det::kSinCosMaxArg}) {
        INFO("x = " << x);
        CHECK(absError(det::sin(x), std::sin(static_cast<long double>(x))) <= 2e-6);
        CHECK(absError(det::cos(x), std::cos(static_cast<long double>(x))) <= 2e-6);
    }
}

TEST_CASE("atan2 gives NaN for NaN, and the limit for one infinity")
{
    for (const float nanValue : kAllNaNs) {
        INFO("nan bits " << bitsOf(nanValue));
        CHECK(isCanonicalNaN(det::atan2(nanValue, 1.0f)));
        CHECK(isCanonicalNaN(det::atan2(1.0f, nanValue)));
        CHECK(isCanonicalNaN(det::atan2(nanValue, nanValue)));
        CHECK(isCanonicalNaN(det::atan2(nanValue, kInf)));
        CHECK(isCanonicalNaN(det::atan2(kInf, nanValue)));
        CHECK(isCanonicalNaN(det::atan2(nanValue, 0.0f)));
        CHECK(isCanonicalNaN(det::atan2(0.0f, nanValue)));
    }

    // One infinity is a limit, as in std::atan2.
    CHECK(det::atan2(kInf, 1.0f) == kHalfPi);
    CHECK(det::atan2(-kInf, 1.0f) == -kHalfPi);
    CHECK(det::atan2(kInf, -1.0f) == kHalfPi);
    CHECK(det::atan2(-kInf, -1.0f) == -kHalfPi);
    CHECK(bitsOf(det::atan2(1.0f, kInf)) == 0u);
    CHECK(bitsOf(det::atan2(-1.0f, kInf)) == kSignBit);
    CHECK(det::atan2(1.0f, -kInf) == kPi);
    CHECK(det::atan2(-1.0f, -kInf) == -kPi);
}

TEST_CASE("atan2 of two infinities is NaN, where std::atan2 gives a quarter or three quarters of pi")
{
    for (const float y : {kInf, -kInf}) {
        for (const float x : {kInf, -kInf}) {
            INFO("y = " << y << ", x = " << x);
            CHECK(isCanonicalNaN(det::atan2(y, x)));
        }
    }
}

TEST_CASE("atan2 of huge values is finite and right")
{
    for (const float huge : kHugeValues) {
        for (const float y : {huge, -huge, 1.0f, -1.0f, 0.0f}) {
            for (const float x : {huge, -huge, 1.0f, -1.0f, 0.0f}) {
                if (y == 0.0f && x == 0.0f) {
                    continue;
                }
                INFO("y = " << y << ", x = " << x);
                const float got = det::atan2(y, x);
                CHECK(absError(got, std::atan2(static_cast<long double>(y), static_cast<long double>(x))) <= 2e-6);
            }
        }
    }
}

TEST_CASE("acos clamps its argument to [-1, 1]")
{
    CHECK(bitsOf(det::acos(1.5f)) == 0u);
    CHECK(det::acos(-1.5f) == kPi);
    CHECK(bitsOf(det::acos(std::nextafter(1.0f, kInf))) == 0u);
    CHECK(det::acos(std::nextafter(-1.0f, -kInf)) == kPi);

    CHECK(bitsOf(det::acos(kInf)) == 0u);
    CHECK(det::acos(-kInf) == kPi);
    for (const float huge : kHugeValues) {
        INFO("huge = " << huge);
        CHECK(bitsOf(det::acos(huge)) == 0u);
        CHECK(det::acos(-huge) == kPi);
    }
}

TEST_CASE("acos of NaN is NaN")
{
    for (const float nanValue : kAllNaNs) {
        INFO("nan bits " << bitsOf(nanValue));
        CHECK(isCanonicalNaN(det::acos(nanValue)));
    }
}

TEST_CASE("exp overflows to +infinity and underflows to +0")
{
    CHECK(det::exp(100.0f) == kInf);
    CHECK(bitsOf(det::exp(-100.0f)) == 0u);

    CHECK(det::exp(kInf) == kInf);
    CHECK(bitsOf(det::exp(-kInf)) == 0u);
    for (const float huge : kHugeValues) {
        INFO("huge = " << huge);
        CHECK(det::exp(huge) == kInf);
        CHECK(bitsOf(det::exp(-huge)) == 0u); // +0, not -0
    }
}

TEST_CASE("exp's domain ends at 88.7 and -87.3, and the results beside the ends are normal floats")
{
    // 88.7 is where the result is about 3.3e38 (the largest float is 3.4e38) and -87.3 where it is about 1.2e-38 (the
    // smallest normal float is 1.18e-38), so no result is a denormal, and none is nearly one.
    constexpr float kTop = 88.7f;
    constexpr float kBottom = -87.3f;
    const float atTop = det::exp(kTop);
    const float atBottom = det::exp(kBottom);
    CHECK(atTop < kInf);
    CHECK(relError(atTop, std::exp(static_cast<long double>(kTop))) <= 2e-6);
    CHECK(atBottom >= FLT_MIN);
    CHECK(relError(atBottom, std::exp(static_cast<long double>(kBottom))) <= 2e-6);

    // One float beyond either end the result is the overflow or underflow value.
    CHECK(det::exp(std::nextafter(kTop, kInf)) == kInf);
    CHECK(bitsOf(det::exp(std::nextafter(kBottom, -kInf))) == 0u);
}

TEST_CASE("exp of NaN is NaN")
{
    for (const float nanValue : kAllNaNs) {
        INFO("nan bits " << bitsOf(nanValue));
        CHECK(isCanonicalNaN(det::exp(nanValue)));
    }
}

// ---------------------------------------------------------------------------------------------------------------
// The golden hashes (ADR-002: Linux and Windows must agree to the bit)
// ---------------------------------------------------------------------------------------------------------------

namespace {

// Hashes the bit patterns of results as they are added, in order.
class ResultHash {
  public:
    void add(float result)
    {
        const uint32_t bits = bitsOf(result);
        hash_ = fnv1a64(std::as_bytes(std::span{&bits, 1}), hash_);
    }
    uint64_t value() const { return hash_; }

  private:
    uint64_t hash_ = kFnvOffset;
};

// One hash for each function, so a mismatch says which one differs, and one over every result in the order below.
struct GoldenHashes {
    ResultHash sin;
    ResultHash cos;
    ResultHash exp;
    ResultHash acos;
    ResultHash atan2;
    ResultHash all;
};

GoldenHashes computeGoldenHashes()
{
    GoldenHashes g;
    const auto add = [&g](ResultHash& own, float result) {
        own.add(result);
        g.all.add(result);
    };
    for (int i = 0; i < kTrigCount; ++i) {
        add(g.sin, det::sin(trigInput(i)));
    }
    for (int i = 0; i < kTrigCount; ++i) {
        add(g.cos, det::cos(trigInput(i)));
    }
    for (int i = 0; i < kTrigCount; ++i) {
        add(g.exp, det::exp(expInput(i)));
    }
    for (int i = 0; i < kAcosCount; ++i) {
        add(g.acos, det::acos(acosInput(i)));
    }
    for (int j = 0; j < kAtan2Side; ++j) { // the points (y, x), with x running fastest
        for (int i = 0; i < kAtan2Side; ++i) {
            add(g.atan2, det::atan2(atan2Coordinate(j), atan2Coordinate(i)));
        }
    }
    return g;
}

// 16 hex digits, with no printf: the fixture is read by Linux and Windows builds alike.
std::string hex16(uint64_t value)
{
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string text(16, '0');
    for (int i = 15; i >= 0; --i, value >>= 4u) {
        text[static_cast<size_t>(i)] = kDigits[value & 0xFu];
    }
    return text;
}

// The fixture's lines are "name 16-hex-digits"; blank lines and lines that start with '#' (its SPDX header, and notes)
// are skipped.
std::map<std::string, std::string> readFixture(const std::string& path)
{
    std::ifstream in(path);
    REQUIRE_MESSAGE(in.is_open(), "cannot open the golden fixture " << path);
    std::map<std::string, std::string> values;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty() || line.front() == '#') {
            continue;
        }
        std::istringstream fields(line);
        std::string name;
        std::string hash;
        fields >> name >> hash;
        const bool wellFormed = !name.empty() && !hash.empty(); // doctest cannot decompose a && inside a macro
        REQUIRE_MESSAGE(wellFormed, "malformed fixture line: " << line);
        values[name] = hash;
    }
    return values;
}

} // namespace

TEST_CASE("det maths is bit-identical across platforms")
{
    // The simulation's own floating-point state (FTZ and DAZ on), not whatever this thread happens to have.
    ScopedSimFpState simState;
    REQUIRE(simFpStateActive());

    const GoldenHashes g = computeGoldenHashes();
    const std::pair<std::string, std::string> computed[] = {
        {"sin", hex16(g.sin.value())},   {"cos", hex16(g.cos.value())},     {"exp", hex16(g.exp.value())},
        {"acos", hex16(g.acos.value())}, {"atan2", hex16(g.atan2.value())}, {"all", hex16(g.all.value())},
    };

    // Shown when a hash differs, in the fixture's own format. After a deliberate change to a det:: function, check
    // that the change is the intended one on every platform, then paste these lines into the fixture.
    std::string pasteable;
    for (const auto& [name, hash] : computed) {
        pasteable += name;
        pasteable += ' ';
        pasteable += hash;
        pasteable += '\n';
    }
    INFO("computed here, in the fixture's format:\n" << pasteable);

    const auto expected = readFixture(std::string(KR_FIXTURE_DIR) + "/detmath-golden.txt");
    for (const auto& [name, hash] : computed) {
        INFO("hash of the " << name << " results");
        const auto found = expected.find(name);
        REQUIRE_MESSAGE(found != expected.end(), "the fixture has no line for " << name);
        CHECK(found->second == hash);
    }
}
