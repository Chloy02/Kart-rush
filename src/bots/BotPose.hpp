// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Where a kart will be when a plan made now takes effect (M4 D8, review I1): the server asks each bot at tick S for its
// input at S + 12, so driving and combat both reason about every kart 12 ticks on. Linear and yaw-rate extrapolation
// only; the speed is today's.
#pragma once

#include "core/Vec3.hpp"
#include "sim/kart/KartState.hpp"

namespace kr::bots {

inline constexpr int kPlanAheadTicks = 12; // == net::kBotPlanAheadTicks (D19)

// Planar: forward and right are unit vectors with y = 0, right = cross(up, forward) (the side a positive steer turns
// to), and speed is the planar velocity along today's forward, signed (negative when reversing).
struct PlannedPose {
    core::Vec3 position, forward, right;
    float speed;
};

// position + velocity x t; forward and right turned by angularVelocity.y x t with core::det::sinCos; t = aheadTicks x
// kDt. A kart pointing straight up or down has no heading, and is given +z.
[[nodiscard]] PlannedPose plannedPose(const sim::KartState& k, int aheadTicks = kPlanAheadTicks);

} // namespace kr::bots
