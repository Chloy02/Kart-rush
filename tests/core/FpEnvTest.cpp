// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/FpEnv.hpp"

#include "support/MathTestSupport.hpp"

#include <cfloat>
#include <cstdint>
#include <doctest/doctest.h>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <xmmintrin.h>

using namespace kr::core;
using kr::test::bitsOf;

static_assert(!std::is_copy_constructible_v<ScopedSimFpState>);
static_assert(!std::is_copy_assignable_v<ScopedSimFpState>);
static_assert(!std::is_move_constructible_v<ScopedSimFpState>);
static_assert(!std::is_move_assignable_v<ScopedSimFpState>);

namespace {

// What a thread starts with: round to nearest, every exception masked, denormals kept.
constexpr uint32_t kDefaultMxcsr = 0x1F80;
// Every bit but the six sticky exception flags, which arithmetic sets as a side effect.
constexpr uint32_t kControlBits = 0xFFC0;
constexpr uint32_t kFtzBit = 0x8000;
constexpr uint32_t kDazBit = 0x0040;

// Puts MXCSR back when a test ends, however it ends, so that one that changes it cannot leak into the others, which
// share this thread. It is deliberately not ScopedSimFpState: that is what these tests are about.
class MxcsrRestorer {
  public:
    MxcsrRestorer() : saved_(_mm_getcsr()) {}
    ~MxcsrRestorer() { _mm_setcsr(saved_); }

    MxcsrRestorer(const MxcsrRestorer&) = delete;
    MxcsrRestorer& operator=(const MxcsrRestorer&) = delete;

  private:
    unsigned int saved_;
};

// FLT_MIN * 0.5 is 2^-127, a denormal: only flush-to-zero turns it into 0. The operand and the result are volatile so
// that the compiler can neither fold the product at compile time, where MXCSR does not exist, nor move it to the other
// side of an MXCSR change.
//
// The tests below compare bit patterns, not values: with DAZ on, a denormal compares equal to 0, so a comparison of
// values could not tell a flushed result from one that was not.
uint32_t bitsOfHalfTheSmallestNormal()
{
    volatile float smallest = FLT_MIN;
    volatile float half = smallest * 0.5f;
    return bitsOf(half);
}

// 2^-149 * 2^24 is 2^-125, a normal number: only denormals-are-zero, which reads the operand as 0, makes it 0.
uint32_t bitsOfSmallestDenormalTimes2To24()
{
    volatile float smallest = std::numeric_limits<float>::denorm_min();
    volatile float scaled = smallest * 0x1p24f;
    return bitsOf(scaled);
}

constexpr uint32_t kBitsOfTwoToMinus127 = 0x00400000; // denormal: not flushed
constexpr uint32_t kBitsOfTwoToMinus125 = 0x01000000; // normal: the operand was read as it is

// Whether simFpStateActive() answers true with MXCSR set to `value`. Setting a mask bit to 0 turns that exception on,
// and a thread that raises one dies of SIGFPE, so the value is in force only for the one call, which does no
// floating-point arithmetic.
bool activeWith(uint32_t value)
{
    const unsigned int saved = _mm_getcsr();
    _mm_setcsr(value);
    const bool active = simFpStateActive();
    _mm_setcsr(saved);
    return active;
}

} // namespace

TEST_SUITE("core/fpenv") {
TEST_CASE("kSimMxcsr is round-to-nearest with FTZ and DAZ on and every exception masked")
{
    CHECK(kSimMxcsr == 0x9FC0u);
    CHECK((kSimMxcsr & kFtzBit) != 0u);
    CHECK((kSimMxcsr & kDazBit) != 0u);
    CHECK((kSimMxcsr & 0x1F80u) == 0x1F80u); // bits 7-12: the six exception masks
    CHECK((kSimMxcsr & 0x6000u) == 0u);      // bits 13-14: the rounding mode, 0 being to nearest
    CHECK((kSimMxcsr & 0x003Fu) == 0u);      // bits 0-5: the sticky flags
}

TEST_CASE("under kSimMxcsr a denormal result is flushed to zero")
{
    MxcsrRestorer restore;

    // The control: without FTZ the same product keeps its denormal value, so this test can fail.
    _mm_setcsr(kDefaultMxcsr);
    CHECK(bitsOfHalfTheSmallestNormal() == kBitsOfTwoToMinus127);

    _mm_setcsr(kSimMxcsr);
    CHECK(bitsOfHalfTheSmallestNormal() == 0u);
}

TEST_CASE("under kSimMxcsr a denormal operand is read as zero")
{
    MxcsrRestorer restore;

    _mm_setcsr(kDefaultMxcsr);
    CHECK(bitsOfSmallestDenormalTimes2To24() == kBitsOfTwoToMinus125);

    _mm_setcsr(kSimMxcsr);
    CHECK(bitsOfSmallestDenormalTimes2To24() == 0u);
}

TEST_CASE("each probe answers to its own bit, FTZ for the result and DAZ for the operand")
{
    MxcsrRestorer restore;

    // So a kSimMxcsr that lost one of the two bits would fail the matching test above, not both or neither.
    _mm_setcsr(kDefaultMxcsr | kFtzBit);
    CHECK(bitsOfHalfTheSmallestNormal() == 0u);
    CHECK(bitsOfSmallestDenormalTimes2To24() == kBitsOfTwoToMinus125);

    _mm_setcsr(kDefaultMxcsr | kDazBit);
    CHECK(bitsOfHalfTheSmallestNormal() == kBitsOfTwoToMinus127);
    CHECK(bitsOfSmallestDenormalTimes2To24() == 0u);
}

TEST_CASE("setSimFpState puts the thread into the simulation's state")
{
    MxcsrRestorer restore;

    _mm_setcsr(kDefaultMxcsr);
    CHECK_FALSE(simFpStateActive());

    setSimFpState();
    CHECK(simFpStateActive());
    CHECK((_mm_getcsr() & kControlBits) == kSimMxcsr);
    CHECK(bitsOfHalfTheSmallestNormal() == 0u);
    CHECK(bitsOfSmallestDenormalTimes2To24() == 0u);
}

TEST_CASE("setSimFpState also fixes a state that differs in the rounding mode")
{
    MxcsrRestorer restore;

    // Round toward zero with FTZ but not DAZ: the kind of mix a driver might leave behind. The exceptions stay
    // masked, because a thread that raises an unmasked one dies of SIGFPE, and this must fail as a test, not as a
    // crash.
    _mm_setcsr(0x7F80u | kFtzBit);
    CHECK_FALSE(simFpStateActive());
    setSimFpState();
    CHECK(simFpStateActive());
    CHECK((_mm_getcsr() & kControlBits) == kSimMxcsr);
}

TEST_CASE("simFpStateActive notices a difference in any one setting")
{
    CHECK(activeWith(kSimMxcsr));
    // Bits 6 to 15 are the settings: DAZ, six masks, two rounding bits and FTZ.
    for (unsigned bit = 6; bit <= 15; ++bit) {
        INFO("bit " << bit << " flipped");
        CHECK_FALSE(activeWith(kSimMxcsr ^ (1u << bit)));
    }
    CHECK_FALSE(activeWith(kDefaultMxcsr));
}

TEST_CASE("simFpStateActive ignores the sticky exception flags")
{
    // Arithmetic raises them all the time (an inexact division sets bit 5), so they must not count as leaving the
    // state.
    CHECK(activeWith(kSimMxcsr | 0x003Fu));
    CHECK(activeWith(kSimMxcsr | 0x0020u));
}

TEST_CASE("ScopedSimFpState sets the simulation's state and puts the previous one back")
{
    MxcsrRestorer restore;

    // Neither the default nor the simulation's, in the rounding bits too, so that "restored" cannot be mistaken for
    // "reset to the default".
    constexpr uint32_t kOther = 0x7F80;
    _mm_setcsr(kOther);
    CHECK_FALSE(simFpStateActive());
    {
        ScopedSimFpState scope;
        CHECK(simFpStateActive());
    }
    CHECK((_mm_getcsr() & kControlBits) == kOther);
    CHECK_FALSE(simFpStateActive());
}

TEST_CASE("ScopedSimFpState flushes denormals inside its scope and not outside it")
{
    MxcsrRestorer restore;

    _mm_setcsr(kDefaultMxcsr);
    {
        ScopedSimFpState scope;
        CHECK(bitsOfHalfTheSmallestNormal() == 0u);
        CHECK(bitsOfSmallestDenormalTimes2To24() == 0u);
    }
    CHECK(bitsOfHalfTheSmallestNormal() == kBitsOfTwoToMinus127);
    CHECK(bitsOfSmallestDenormalTimes2To24() == kBitsOfTwoToMinus125);
}

TEST_CASE("ScopedSimFpState scopes nest")
{
    MxcsrRestorer restore;

    _mm_setcsr(kDefaultMxcsr);
    {
        ScopedSimFpState outer;
        {
            ScopedSimFpState inner;
            CHECK(simFpStateActive());
        }
        // The inner scope put back what it found, which was the simulation's state.
        CHECK(simFpStateActive());
    }
    CHECK_FALSE(simFpStateActive());
    CHECK((_mm_getcsr() & kControlBits) == kDefaultMxcsr);
}

TEST_CASE("ScopedSimFpState puts the state back when an exception leaves its scope")
{
    MxcsrRestorer restore;

    _mm_setcsr(kDefaultMxcsr);
    bool caught = false;
    try {
        ScopedSimFpState scope;
        throw std::runtime_error("unwinding through the scope");
    } catch (const std::runtime_error&) {
        caught = true;
    }
    CHECK(caught);
    CHECK((_mm_getcsr() & kControlBits) == kDefaultMxcsr);
}
} // TEST_SUITE("core/fpenv")
