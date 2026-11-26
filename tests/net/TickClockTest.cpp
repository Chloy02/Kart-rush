// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The client's tick clock and its time dilation (Task 9): the rate for a lead, an unknown lead (M7), tick timing in
// integer microseconds, stalls (finding 25), the resync that forgets the lead (Minor 3) and the first predicted tick
// (finding 6).
#include "net/client/TickClock.hpp"

#include "net/model/Wire.hpp"
#include "sim/SimTypes.hpp"

#include <cstdint>
#include <doctest/doctest.h>
#include <iterator>
#include <vector>

using namespace kr::net;
using kr::sim::Tick;

namespace {

// Drives the clock the way a client's pump does, from `fromUs` up to but not including `toUs` in steps of `stepUs`,
// consuming every tick that is due. Returns the ticks it consumed, in order.
std::vector<Tick> drive(TickClock& clock, int64_t fromUs, int64_t toUs, int64_t stepUs)
{
    std::vector<Tick> consumed;
    for (int64_t now = fromUs; now < toUs; now += stepUs) {
        while (clock.dueTicks(now) > 0) {
            consumed.push_back(clock.consume());
        }
    }
    return consumed;
}

doctest::Approx rateOf(double r)
{
    return doctest::Approx(r).epsilon(1e-6);
}

} // namespace

TEST_SUITE("net/smoothing") {
TEST_CASE("dilationRate: 1 in the target range, otherwise 2% per tick of lead, capped at 5%")
{
    CHECK(dilationRate(2) == rateOf(1.00));
    CHECK(dilationRate(1) == rateOf(1.00));
    CHECK(dilationRate(3) == rateOf(1.00));
    CHECK(dilationRate(0) == rateOf(1.04));
    CHECK(dilationRate(-1) == rateOf(1.05));
    CHECK(dilationRate(-3) == rateOf(1.05));
    CHECK(dilationRate(4) == rateOf(0.96));
    CHECK(dilationRate(5) == rateOf(0.95));
    CHECK(dilationRate(10) == rateOf(0.95));
    // The extremes of int8_t, including the unknown marker that callers never pass, stay inside ±5%.
    CHECK(dilationRate(127) == rateOf(0.95));
    CHECK(dilationRate(-127) == rateOf(1.05));
    CHECK(dilationRate(kLeadUnknown) == rateOf(1.05));
    // The exact 1.0 matters: an on-time client's schedule must not wobble.
    CHECK(dilationRate(2) == 1.0f);
}

TEST_CASE("a fresh clock runs at rate 1 with nothing due and nothing to resync")
{
    TickClock clock;
    CHECK(clock.rate() == 1.0f);
    CHECK(clock.dueTicks(5'000'000) == 0);
    CHECK_FALSE(clock.needsResync(5'000'000));
}

TEST_CASE("an unknown lead is ignored")
{
    SUBCASE("it leaves the rate where the last known lead put it")
    {
        TickClock clock;
        clock.start(0, 100);
        clock.onLeadReport(0);
        CHECK(clock.rate() == rateOf(1.04));
        clock.onLeadReport(kLeadUnknown);
        CHECK(clock.rate() == rateOf(1.04));
    }
    SUBCASE("on a fresh clock, any number of them never ask for a resync")
    {
        TickClock clock;
        clock.start(0, 100);
        for (int i = 0; i < 1000; ++i) {
            clock.onLeadReport(kLeadUnknown);
        }
        CHECK(clock.rate() == 1.0f);
        CHECK_FALSE(clock.needsResync(0));
        // Reading −128 as a lead would be |lead| = 128 > 16; storing it would resync on every call from here on.
        CHECK_FALSE(clock.needsResync(1));
    }
    SUBCASE("after a lead of 20, the next unknown one does not clear the pending resync")
    {
        TickClock clock;
        clock.start(0, 100);
        clock.onLeadReport(20);
        CHECK(clock.needsResync(0));
        clock.onLeadReport(kLeadUnknown);
        CHECK(clock.needsResync(0));
        CHECK(clock.rate() == rateOf(0.95));
    }
}

TEST_CASE("needsResync follows the last known lead, with ±16 still allowed")
{
    TickClock clock;
    clock.start(0, 100);
    for (const int lead : {16, -16, 0, 3, -1}) {
        clock.onLeadReport(static_cast<int8_t>(lead));
        CHECK_FALSE(clock.needsResync(0));
    }
    for (const int lead : {17, -17, 20, 127, -127}) {
        clock.onLeadReport(static_cast<int8_t>(lead));
        CHECK(clock.needsResync(0));
        // A later known lead in range replaces it: only the last one counts.
        clock.onLeadReport(2);
        CHECK_FALSE(clock.needsResync(0));
    }
}

TEST_CASE("a resync clears the last known lead")
{
    TickClock clock;
    clock.start(0, 100);
    clock.onLeadReport(20);
    REQUIRE(clock.needsResync(0));

    clock.resync(1'000, 200);
    CHECK_FALSE(clock.needsResync(1'000));
    // An unknown lead after the resync says nothing either way.
    clock.onLeadReport(kLeadUnknown);
    CHECK_FALSE(clock.needsResync(1'000));
    // It stays clear until a new known lead beyond ±16 arrives.
    clock.onLeadReport(5);
    CHECK_FALSE(clock.needsResync(1'000));
    clock.onLeadReport(-20);
    CHECK(clock.needsResync(1'000));
}

TEST_CASE("a resync also forgets the rate that the old lead set, and restarts the schedule at the given tick")
{
    TickClock clock;
    clock.start(0, 100);
    clock.onLeadReport(0);
    REQUIRE(clock.rate() == rateOf(1.04));

    clock.resync(7'000'000, 500);
    CHECK(clock.rate() == 1.0f);
    CHECK(clock.dueTicks(7'000'000) == 1);
    CHECK(clock.consume() == 500u);
    CHECK(clock.dueTicks(7'000'000 + 16'665) == 0);
    CHECK(clock.dueTicks(7'000'000 + 16'666) == 1);
    CHECK(clock.consume() == 501u);
}

TEST_CASE("at rate 1 exactly 60 ticks are due per 1,000,000 us, from any start time, and never drift")
{
    for (const int64_t t0 : {int64_t{0}, int64_t{123'456'789}, int64_t{9'000'000'000'000}}) {
        CAPTURE(t0);
        TickClock clock;
        clock.start(t0, 1000);

        // The first tick starts at start() itself, so one second of ticks is the 60 that start in [t0, t0 + 1 s).
        CHECK(clock.dueTicks(t0) == 1);
        const std::vector<Tick> firstSecond = drive(clock, t0, t0 + 1'000'000, 1'000);
        REQUIRE(firstSecond.size() == 60);
        for (std::size_t i = 0; i < firstSecond.size(); ++i) {
            CHECK(firstSecond[i] == 1000 + i);
        }
        // Tick 60 starts exactly one second in, to the microsecond.
        CHECK(clock.dueTicks(t0 + 999'999) == 0);
        CHECK(clock.dueTicks(t0 + 1'000'000) == 1);

        // A long run, stepped at an awkward 7 ms: 100 s is 6000 ticks exactly, with tick 6000 on the boundary.
        TickClock longRun;
        longRun.start(t0, 0);
        const std::vector<Tick> hundredSeconds = drive(longRun, t0, t0 + 100'000'000, 7'001);
        CHECK(hundredSeconds.size() == 6000);
        CHECK(longRun.dueTicks(t0 + 100'000'000 - 1) == 0);
        CHECK(longRun.dueTicks(t0 + 100'000'000) == 1);
    }
}

TEST_CASE("each tick starts at the integer microsecond that the rate puts it on")
{
    TickClock clock;
    clock.start(0, 0);
    // 1,000,000 / 60 = 16,666.67 us: the starts are the floors of k × that.
    const int64_t starts[] = {0, 16'666, 33'333, 50'000, 66'666, 83'333, 100'000};
    // Consuming in order, a tick is due at its start and not a microsecond before.
    for (std::size_t k = 0; k < std::size(starts); ++k) {
        if (starts[k] > 0) {
            CHECK(clock.dueTicks(starts[k] - 1) == 0);
        }
        CHECK(clock.dueTicks(starts[k]) == 1);
        CHECK(clock.consume() == k);
    }
}

TEST_CASE("at a dilated rate the ticks come that much faster or slower")
{
    SUBCASE("1.05: 63 +-1 ticks per second")
    {
        TickClock clock;
        clock.start(0, 0);
        clock.onLeadReport(-3);
        REQUIRE(clock.rate() == rateOf(1.05));
        const std::vector<Tick> ticks = drive(clock, 0, 1'000'000, 500);
        CHECK(ticks.size() >= 62);
        CHECK(ticks.size() <= 64);
    }
    SUBCASE("0.95: 57 +-1 ticks per second")
    {
        TickClock clock;
        clock.start(0, 0);
        clock.onLeadReport(10);
        REQUIRE(clock.rate() == rateOf(0.95));
        const std::vector<Tick> ticks = drive(clock, 0, 1'000'000, 500);
        CHECK(ticks.size() >= 56);
        CHECK(ticks.size() <= 58);
    }
    SUBCASE("1.05 over 100 s: 6300 ticks to within one, so the dilation itself does not drift")
    {
        TickClock clock;
        clock.start(0, 0);
        clock.onLeadReport(-3);
        const std::vector<Tick> ticks = drive(clock, 0, 100'000'000, 3'000);
        CHECK(ticks.size() >= 6299);
        CHECK(ticks.size() <= 6301);
    }
}

TEST_CASE("a rate change mid-run never loses, repeats or reorders a tick")
{
    TickClock clock;
    clock.start(1'000, 50);
    std::vector<Tick> all;
    const int8_t leads[] = {2, 0, -3, 4, 10, 2, 1, 5, -1, 3};
    int64_t now = 1'000;
    for (const int8_t lead : leads) {
        clock.onLeadReport(lead);
        const std::vector<Tick> some = drive(clock, now, now + 373'000, 1'700);
        all.insert(all.end(), some.begin(), some.end());
        now += 373'000;
    }
    REQUIRE(!all.empty());
    for (std::size_t i = 0; i < all.size(); ++i) {
        CHECK(all[i] == 50 + i);
    }
}

TEST_CASE("a stall forces a resync")
{
    SUBCASE("a 2 s clock jump leaves far more than 8 ticks due")
    {
        TickClock clock;
        clock.start(0, 100);
        CHECK(clock.consume() == 100u);
        CHECK_FALSE(clock.needsResync(16'000));
        CHECK(clock.dueTicks(2'000'000) > kMaxDueTicks);
        CHECK(clock.needsResync(2'000'000));
        // Recovery: the pump resyncs instead of fast-forwarding, and is back on schedule from the new tick.
        clock.resync(2'000'000, 250);
        CHECK_FALSE(clock.needsResync(2'000'000));
        CHECK(clock.dueTicks(2'000'000) == 1);
        CHECK(clock.consume() == 250u);
    }
    SUBCASE("8 due ticks are not a stall, 9 are")
    {
        TickClock clock;
        clock.start(0, 0);
        // Ticks 0 to 7 have started by 116,666 us (7 × 16,666.67 floored); tick 8 starts at 133,333.
        CHECK(clock.dueTicks(116'666) == 8);
        CHECK_FALSE(clock.needsResync(116'666));
        CHECK(clock.dueTicks(133'332) == 8);
        CHECK(clock.dueTicks(133'333) == 9);
        CHECK(clock.needsResync(133'333));
    }
    SUBCASE("a lead of 20 does too, with nothing due")
    {
        TickClock clock;
        clock.start(0, 100);
        CHECK_FALSE(clock.needsResync(0));
        clock.onLeadReport(20);
        CHECK(clock.needsResync(0));
    }
    SUBCASE("a jump of hours returns promptly, saturated")
    {
        TickClock clock;
        clock.start(0, 0);
        const int due = clock.dueTicks(int64_t{36'000} * 1'000'000);
        CHECK(due > kMaxDueTicks);
        CHECK(due <= kDueTicksCap);
        CHECK(clock.needsResync(int64_t{36'000} * 1'000'000));
    }
}

TEST_CASE("a reading before the next tick's start has nothing due")
{
    TickClock clock;
    clock.start(5'000, 10);
    CHECK(clock.dueTicks(4'999) == 0);
    CHECK(clock.dueTicks(0) == 0);
    CHECK_FALSE(clock.needsResync(0));
}

TEST_CASE("initialPredictedTick uses the whole RTT plus 3")
{
    CHECK(initialPredictedTick(1000, 150'000) == 1012u);
    // ceil, not round: any part of a tick counts as a whole one.
    CHECK(initialPredictedTick(1000, 0) == 1003u);
    CHECK(initialPredictedTick(1000, 1) == 1004u);
    CHECK(initialPredictedTick(1000, 16'666) == 1004u);
    CHECK(initialPredictedTick(1000, 16'667) == 1005u);
    CHECK(initialPredictedTick(1000, 250'000) == 1018u);
    // Bad estimates cannot overflow or wrap backwards.
    CHECK(initialPredictedTick(1000, -5) == 1003u);
    CHECK(initialPredictedTick(1000, INT64_MAX) == 1000u + 3600u + 3u);
    CHECK(initialPredictedTick(1000, INT64_MIN) == 1003u);
}

TEST_CASE("tickProgress: 0 before a tick is consumed, then how far through the last consumed tick, clamped to [0, 1]")
{
    TickClock clock;
    CHECK(clock.tickProgress(0) == 0.0f);
    clock.start(1'000, 7);
    CHECK(clock.tickProgress(1'000) == 0.0f);
    CHECK(clock.tickProgress(50'000) == 0.0f); // due, even overdue, but not consumed
    REQUIRE(clock.dueTicks(1'000) == 1);
    CHECK(clock.consume() == 7);

    // Tick 7 runs from 1,000 to 17,666 at rate 1.
    CHECK(clock.tickProgress(1'000) == 0.0f);
    CHECK(clock.tickProgress(1'000 + 8'333) == doctest::Approx(0.5).epsilon(1e-4));
    CHECK(clock.tickProgress(17'665) < 1.0f);
    CHECK(clock.tickProgress(17'666) == 1.0f);
    CHECK(clock.tickProgress(40'000) == 1.0f); // overdue: tick 8 has started and is not consumed yet
    CHECK(clock.tickProgress(999) == 0.0f);    // a reading before the tick's start

    // The next tick starts from 0 at its own start. Its length is fixed when it is consumed, at that rate: 0.95 here.
    clock.onLeadReport(10);
    REQUIRE(clock.dueTicks(17'666) == 1);
    CHECK(clock.consume() == 8);
    CHECK(clock.tickProgress(17'666) == 0.0f);
    const double dilatedUs = 1e6 / (60 * 0.95);
    CHECK(clock.tickProgress(17'666 + static_cast<int64_t>(dilatedUs / 2)) == doctest::Approx(0.5).epsilon(1e-3));

    // A resync starts over: nothing consumed on the new timeline yet.
    clock.resync(100'000, 3);
    CHECK(clock.tickProgress(105'000) == 0.0f);
}
} // TEST_SUITE("net/smoothing")
