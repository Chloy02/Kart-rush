// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The client's tick clock, with time dilation. The client predicts ahead of the server, and the server reports how far
// ahead as a lead: the newest input's tick minus the server's next tick, as it arrived (net/model/Wire.hpp, item 9). An
// input that arrives with a lead of 1–3 ticks is on time. Less than 1 and the server would run out of inputs and guess;
// more than 3 and every correction costs more replayed ticks. So the clock runs its ticks a little faster or slower
// (at most ±5%, ADR-004) until the lead is back in range, and a client too far off to catch up that way resyncs.
//
// This is presentation-side timing, not simulation: it decides WHEN a tick is simulated, never what it computes.
#pragma once

#include "sim/SimTypes.hpp"

#include <cstdint>

namespace kr::net {

inline constexpr int kTargetLeadTicks = 2;   // the middle of ADR-004's 1–3
inline constexpr float kMaxDilation = 0.05f; // ADR-004: ±5%
// A last known lead beyond this, in either direction, is too far for dilation to fix in reasonable time: resync.
inline constexpr int kResyncLeadTicks = 16;
// More ticks due than this at once is a stall (an alt-tab, a debugger, a slow frame). Fast-forwarding through them
// would run the sim for a long time in one frame, with inputs sampled all at once, so resync instead.
inline constexpr int kMaxDueTicks = 8;
// dueTicks() counts no further than this: anything above kMaxDueTicks is already a stall, and a clock that jumped by
// hours must not loop for hours.
inline constexpr int kDueTicksCap = 64;

// The clock's speed for a lead: 1 while the lead is in [1, 3]; otherwise 1 + clamp(0.02 × (2 − lead), −0.05, +0.05).
// A small lead means the client is late, so it runs faster (> 1); a big one means it is too far ahead, so it runs
// slower (< 1). Defined for every int8_t, including kLeadUnknown, which callers never pass.
[[nodiscard]] float dilationRate(int8_t leadTicks);

// The first tick to predict, when the first snapshot S arrives: S + ceil(rtt × 60 / 1,000,000) + 3. S is already half
// an RTT old on arrival, and an input sent now needs another half to get back, so the whole RTT counts (finding 6); the
// 3 is the lead's top, so that the server never runs dry. A negative rtt counts as 0 and one above 60 s as 60 s, so
// that a bad estimate cannot overflow.
[[nodiscard]] sim::Tick initialPredictedTick(sim::Tick snapshotTick, int64_t rttUs);

// Single-threaded, like the client that owns it. Every time is the client's Clock reading, in microseconds.
//
// Tick start times are exact integers: the first tick starts at the time given to start(), and each later one is its
// predecessor's start plus 10^12 / (60 × rate in ppm) microseconds, with the remainder carried to the next tick. So 60
// ticks at rate 1 take exactly 1,000,000 µs, and nothing drifts, however long the clock runs.
class TickClock {
  public:
    // The clock's first tick, `firstTick`, starts at nowUs, so it is due at once. The rate is 1, with no lead known.
    void start(int64_t nowUs, sim::Tick firstTick);

    // The lead that a snapshot reported. kLeadUnknown (the server had no sample) is ignored entirely: it neither moves
    // the rate nor becomes the "last known lead" (M7: a fresh server has none, and −128 read as a lead would fire a
    // resync at once). Any other value becomes the last known lead and sets the rate. The next tick's start time is
    // already fixed; the new rate spaces the ticks after it.
    void onLeadReport(int8_t leadTicks);

    [[nodiscard]] float rate() const;

    // How many ticks have started by nowUs and not been consumed. Saturates at kDueTicksCap.
    [[nodiscard]] int dueTicks(int64_t nowUs) const;

    // The tick to simulate now; the clock moves on to the next. Call it only while dueTicks() > 0: the clock does not
    // check, and a tick taken early would make the next one's start time a lie.
    sim::Tick consume();

    // How far nowUs is between the start of the last tick consumed and the start of the next one, clamped to [0, 1]:
    // the render alpha (M2, D10). 0 before any tick has been consumed since start() or resync().
    [[nodiscard]] float tickProgress(int64_t nowUs) const;

    // The last KNOWN lead is beyond ±kResyncLeadTicks, or more than kMaxDueTicks ticks are due (finding 25, M7).
    [[nodiscard]] bool needsResync(int64_t nowUs) const;

    // Start again from `tick` at nowUs, after a stall or a lead too big to dilate away. It forgets the last known lead
    // (Minor 3: it was measured before the resync, and the server's 30-tick window still holds ticks from then), and
    // with it the rate: a clock with no known lead runs at 1, as after start().
    void resync(int64_t nowUs, sim::Tick tick);

  private:
    // Moves a start time on by one tick at the current rate; `remainder` is the fraction of a microsecond carried.
    void advance(int64_t& startUs, int64_t& remainder) const;
    void setRate(float rate);

    bool started_ = false;
    sim::Tick nextTick_ = 0;
    int64_t nextStartUs_ = 0; // when nextTick_ starts
    bool consumedAny_ = false;
    int64_t lastStartUs_ = 0; // when the last tick consumed started; meaningful only while consumedAny_
    int64_t remainder_ = 0;   // in [0, denominator_): what advance() carries between ticks
    float rate_ = 1.0f;
    int64_t denominator_ = sim::kTickHz * 1'000'000; // 60 × rate in ppm: a tick lasts 10^12 / denominator_ µs
    bool leadKnown_ = false;
    int8_t lastLead_ = 0; // meaningful only while leadKnown_
};

} // namespace kr::net
