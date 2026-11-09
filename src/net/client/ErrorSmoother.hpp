// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Error smoothing: when prediction is corrected, the simulation's position jumps to its new value, and what the player
// sees must not. Each seat keeps a position offset, so that "rendered = sim + offset" stays where it was on the
// correction tick, and the offset then decays away.
//
// This is presentation, not simulation (ADR-004): nothing here reaches WorldState or a hash, so plain floats are fine,
// and the rendered position of a kart is never fed back into the sim. Position only in M1; orientation joins it with
// rendering in M2.
#pragma once

#include "core/Vec3.hpp"
#include "sim/SimTypes.hpp"

#include <array>
#include <cstdint>

namespace kr::net {

// ADR-004: a correction over 2 m snaps (smoothing that large would drag the kart across the arena, and a long slide
// hides real teleports), and one under 0.1 m is ignored (invisible, and not worth the render work).
inline constexpr float kSnapDistance = 2.0f, kIgnoreDistance = 0.1f;
// The decay per tick. A plan decision, as ADR-004 gives no rate: 0.9 per tick has a half-life of about 6.6 ticks
// (110 ms), and is below 0.1 of its start after 22 ticks.
inline constexpr float kDecayPerTick = 0.9f;
// ADR-004: a "visible correction" is a jump of more than 0.5 m.
inline constexpr float kVisibleJump = 0.5f;
// What lets visibleJumps() count only snaps: a smoothed correction's largest per-tick move is below a visible jump.
static_assert((1.0f - kDecayPerTick) * kSnapDistance < kVisibleJump);

class ErrorSmoother {
  public:
    // The simulation's position of `seat` was simBefore until this correction and is simAfter now, so the rendered
    // position, sim + offset, must be the same on both sides: offset = (simBefore + offset) − simAfter. A second
    // correction while an offset is still decaying therefore adds to it and never counts the first one again.
    //  - |new offset| > kSnapDistance: the offset becomes 0 (a snap): the rendered position jumps by the whole error,
    //    and that counts in visibleJumps().
    //  - |new offset| < kIgnoreDistance: the offset becomes 0; the jump is too small to see.
    // A seat out of range is ignored. A position with a non-finite component is a snap rather than undefined
    // behaviour: NaN fails every comparison, so the test is written as "not within the snap distance".
    void onCorrection(uint8_t seat, core::Vec3 simBefore, core::Vec3 simAfter);

    // One simulated tick has passed: every offset decays by kDecayPerTick. An offset that has become too small to see
    // is set to exactly 0, so that a settled kart renders exactly where the sim is, and the offset never decays into
    // denormal floats.
    void advanceTick();

    // The position to draw: the simulation's position plus the seat's offset. A seat out of range gives simPosition.
    [[nodiscard]] core::Vec3 renderPosition(uint8_t seat, core::Vec3 simPosition) const;

    // Corrections after which the rendered position jumped by more than kVisibleJump in a single tick (per tick, not
    // per rendered frame: a frame that spans several ticks can show a larger move). Only a snap can do it: a smoothed
    // correction leaves the rendered position where it was, and the decay moves it by at most (1 − kDecayPerTick) ×
    // kSnapDistance = 0.2 m per tick. This is the counter ADR-004's "at most one visible correction per 10 s" gate
    // reads.
    [[nodiscard]] uint32_t visibleJumps(uint8_t seat) const;

  private:
    std::array<core::Vec3, sim::kMaxKarts> offset_{};
    std::array<uint32_t, sim::kMaxKarts> jumps_{};
};

} // namespace kr::net
