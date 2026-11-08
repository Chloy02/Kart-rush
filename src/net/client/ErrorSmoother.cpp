// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/client/ErrorSmoother.hpp"

namespace kr::net {

namespace {

// An offset shorter than this (0.1 mm) is far below what a pixel can show, so it settles to exactly 0.
constexpr float kSettledOffset = 1.0e-4f;

[[nodiscard]] constexpr bool seatInRange(uint8_t seat)
{
    return seat < sim::kMaxKarts;
}

} // namespace

void ErrorSmoother::onCorrection(uint8_t seat, core::Vec3 simBefore, core::Vec3 simAfter)
{
    if (!seatInRange(seat)) {
        return;
    }
    // Squared lengths: no square root, and a bound compared against its own square is exact at the bound.
    const core::Vec3 next = (simBefore + offset_[seat]) - simAfter;
    const float distSq = core::lengthSq(next);

    // "Not within" rather than "beyond": a NaN or infinite position fails every comparison, and must snap instead of
    // leaving a NaN offset that would poison the rendered position for good.
    if (!(distSq <= kSnapDistance * kSnapDistance)) {
        offset_[seat] = {};
        ++jumps_[seat];
        return;
    }
    // Under kIgnoreDistance the rendered position jumps by less than that, which no one sees, so there is no offset.
    offset_[seat] = distSq < kIgnoreDistance * kIgnoreDistance ? core::Vec3{} : next;
}

void ErrorSmoother::advanceTick()
{
    for (core::Vec3& offset : offset_) {
        offset *= kDecayPerTick;
        if (core::lengthSq(offset) < kSettledOffset * kSettledOffset) {
            offset = {};
        }
    }
}

core::Vec3 ErrorSmoother::renderPosition(uint8_t seat, core::Vec3 simPosition) const
{
    return seatInRange(seat) ? simPosition + offset_[seat] : simPosition;
}

uint32_t ErrorSmoother::visibleJumps(uint8_t seat) const
{
    return seatInRange(seat) ? jumps_[seat] : 0;
}

} // namespace kr::net
