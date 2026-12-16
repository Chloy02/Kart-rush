// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/client/ErrorSmoother.hpp"

#include <cmath>

namespace kr::net {

namespace {

// An offset shorter than this (0.1 mm) is far below what a pixel can show, so it settles to exactly 0. A rotation
// offset settles when its axis part, sin(angle / 2), is below the same number: about 0.01 degrees.
constexpr float kSettledOffset = 1.0e-4f;

[[nodiscard]] constexpr bool seatInRange(uint8_t seat)
{
    return seat < sim::kMaxKarts;
}

[[nodiscard]] constexpr bool isIdentity(core::Quat q)
{
    return q.x == 0.0f && q.y == 0.0f && q.z == 0.0f;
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

void ErrorSmoother::onCorrection(uint8_t seat, core::Vec3 simBefore, core::Vec3 simAfter, core::Quat rotBefore,
                                 core::Quat rotAfter)
{
    onCorrection(seat, simBefore, simAfter);
    if (!seatInRange(seat)) {
        return;
    }
    // normalized() turns a non-finite rotation into the identity, which would smooth a bogus offset: so it snaps first.
    const float sum =
        rotBefore.x + rotBefore.y + rotBefore.z + rotBefore.w + rotAfter.x + rotAfter.y + rotAfter.z + rotAfter.w;
    const core::Quat next =
        core::normalized(rotation_[seat] * core::normalized(rotBefore) * core::conjugate(core::normalized(rotAfter)));
    const float w = std::fabs(next.w);
    rotation_[seat] = !std::isfinite(sum) || w < kSnapAngleCos || w > kIgnoreAngleCos ? core::Quat{} : next;
}

void ErrorSmoother::advanceTick()
{
    for (core::Vec3& offset : offset_) {
        offset *= kDecayPerTick;
        if (core::lengthSq(offset) < kSettledOffset * kSettledOffset) {
            offset = {};
        }
    }
    for (core::Quat& q : rotation_) {
        const float k = q.w < 0.0f ? -kDecayPerTick : kDecayPerTick; // q and -q are one rotation: the shorter arc
        q = core::normalized({k * q.x, k * q.y, k * q.z, k * q.w + (1.0f - kDecayPerTick)});
        if (q.x * q.x + q.y * q.y + q.z * q.z < kSettledOffset * kSettledOffset) {
            q = {};
        }
    }
}

core::Vec3 ErrorSmoother::renderPosition(uint8_t seat, core::Vec3 simPosition) const
{
    return seatInRange(seat) ? simPosition + offset_[seat] : simPosition;
}

core::Quat ErrorSmoother::renderRotation(uint8_t seat, core::Quat simRotation) const
{
    if (!seatInRange(seat) || isIdentity(rotation_[seat])) {
        return simRotation;
    }
    return core::normalized(rotation_[seat] * simRotation);
}

uint32_t ErrorSmoother::visibleJumps(uint8_t seat) const
{
    return seatInRange(seat) ? jumps_[seat] : 0;
}

} // namespace kr::net
