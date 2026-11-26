// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/client/TickClock.hpp"

#include "net/model/Wire.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdlib>

namespace kr::net {

namespace {

constexpr int64_t kUsPerSecond = 1'000'000;
constexpr int64_t kPpm = 1'000'000;
// A tick lasts kUsPerSecond / (kTickHz × rate) microseconds, which with the rate as ppm / 10^6 is
// 10^12 / (kTickHz × ppm): an integer numerator over TickClock::denominator_.
constexpr int64_t kTickNumerator = kUsPerSecond * kPpm;

// ADR-004's on-time lead: an input that arrives 1 to 3 ticks ahead of the server's next tick.
constexpr int kOnTimeLeadLow = 1, kOnTimeLeadHigh = 3;
// The first tick is predicted this far beyond the whole RTT: the top of the on-time lead.
constexpr int kInitialLeadTicks = kOnTimeLeadHigh;
// initialPredictedTick() treats a longer RTT as this one, so that the multiplication below cannot overflow. Past a
// minute the connection is dead and the caller's stall handling has long since taken over.
constexpr int64_t kMaxRttUs = 60 * kUsPerSecond;

} // namespace

float dilationRate(int8_t leadTicks)
{
    if (leadTicks >= kOnTimeLeadLow && leadTicks <= kOnTimeLeadHigh) {
        return 1.0f;
    }
    const float slope = 0.02f * static_cast<float>(kTargetLeadTicks - leadTicks);
    return 1.0f + std::clamp(slope, -kMaxDilation, kMaxDilation);
}

sim::Tick initialPredictedTick(sim::Tick snapshotTick, int64_t rttUs)
{
    const int64_t rtt = std::clamp<int64_t>(rttUs, 0, kMaxRttUs);
    // Integer ceil of rtt × 60 / 10^6: a part of a tick still costs the whole tick.
    const int64_t rttTicks = (rtt * sim::kTickHz + kUsPerSecond - 1) / kUsPerSecond;
    return snapshotTick + static_cast<sim::Tick>(rttTicks + kInitialLeadTicks);
}

void TickClock::start(int64_t nowUs, sim::Tick firstTick)
{
    started_ = true;
    nextTick_ = firstTick;
    nextStartUs_ = nowUs;
    remainder_ = 0;
    consumedAny_ = false;
    leadKnown_ = false;
    lastLead_ = 0;
    setRate(1.0f);
}

void TickClock::onLeadReport(int8_t leadTicks)
{
    // Not even recorded: a server with no sample reports kLeadUnknown, and as a number it would read as a lead of −128.
    if (leadTicks == kLeadUnknown) {
        return;
    }
    leadKnown_ = true;
    lastLead_ = leadTicks;
    setRate(dilationRate(leadTicks));
}

float TickClock::rate() const
{
    return rate_;
}

int TickClock::dueTicks(int64_t nowUs) const
{
    if (!started_) {
        return 0;
    }
    // Walk the schedule on copies of its state, so that counting does not move the clock.
    int64_t startUs = nextStartUs_;
    int64_t remainder = remainder_;
    int due = 0;
    while (due < kDueTicksCap && startUs <= nowUs) {
        ++due;
        advance(startUs, remainder);
    }
    return due;
}

sim::Tick TickClock::consume()
{
    assert(started_ && "consume() before start()");
    consumedAny_ = true;
    lastStartUs_ = nextStartUs_;
    advance(nextStartUs_, remainder_);
    return nextTick_++;
}

float TickClock::tickProgress(int64_t nowUs) const
{
    if (!consumedAny_) {
        return 0.0f;
    }
    // consume() has already moved nextStartUs_ on, so the tick's length is the one its rate gave it then.
    const double progress =
        static_cast<double>(nowUs - lastStartUs_) / static_cast<double>(nextStartUs_ - lastStartUs_);
    return static_cast<float>(std::clamp(progress, 0.0, 1.0));
}

bool TickClock::needsResync(int64_t nowUs) const
{
    if (leadKnown_ && std::abs(static_cast<int>(lastLead_)) > kResyncLeadTicks) {
        return true;
    }
    return dueTicks(nowUs) > kMaxDueTicks;
}

void TickClock::resync(int64_t nowUs, sim::Tick tick)
{
    // Starting afresh is exactly what a resync needs: the new tick at the new time, and no lead from before it.
    start(nowUs, tick);
}

void TickClock::advance(int64_t& startUs, int64_t& remainder) const
{
    startUs += kTickNumerator / denominator_;
    remainder += kTickNumerator % denominator_;
    if (remainder >= denominator_) {
        remainder -= denominator_;
        ++startUs;
    }
}

void TickClock::setRate(float rate)
{
    const int64_t denominator = sim::kTickHz * static_cast<int64_t>(std::llround(static_cast<double>(rate) * kPpm));
    if (denominator != denominator_) {
        // The carried fraction was in units of the old denominator. Dropping it costs under 1 µs, once per change of
        // rate, and the rate takes only five values.
        remainder_ = 0;
    }
    rate_ = rate;
    denominator_ = denominator;
}

} // namespace kr::net
