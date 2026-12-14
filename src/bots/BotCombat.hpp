// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Combat decisions (M4 D10, D11): goals, targets, ADR-006's fire rules for M3's four weapons, and aim. Pure functions
// of the world and what the brain measured; poses come from BotPose.hpp. Task 4 owns this header in wave A: additions
// only.
#pragma once

#include "bots/BotSkill.hpp"
#include "core/Vec3.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/KartState.hpp"

#include <array>
#include <cstdint>
#include <span>

namespace kr::bots {

inline constexpr float kRocketRange = 40.0f, kMineRange = 15.0f;
inline constexpr float kAheadCos = 0.8660254f; // 30 deg: the Stinger's and the Spike Ring's "ahead"
inline constexpr float kBehindCos = -0.5f;     // 120 deg: "behind", for mines

struct Sight {
    // m: a straight line when clear, else NavGraph::pathDistance; +inf: none
    std::array<float, sim::kMaxKarts> distance{};
    uint8_t clear = 0; // bit s: NavQuery::clearLine from me to seat s
};

[[nodiscard]] uint8_t chooseTarget(const sim::WorldState& w, uint8_t me, uint8_t botMask, const Sight& s,
                                   const BotSkillDef& skill, uint8_t current); // kNoSeat when none
// boxDistance: pathDistance from me to each loot point (+inf unreachable). Ties: the straight line, then the index.
[[nodiscard]] int chooseBox(const sim::WorldState& w, uint8_t me, std::span<const core::Vec3> lootPoints,
                            std::span<const float> boxDistance); // -1 when none
// Where to point the kart for a Tri-Rocket at `target`, on planned poses: the intercept (6-tick wind-up at the muzzle,
// then 35 m/s along the forward plus the kart's velocity) or the planned position; then aimDraw x aimError sideways.
[[nodiscard]] core::Vec3 rocketAim(const sim::KartState& me, const sim::KartState& target, const BotSkillDef& skill,
                                   float aimDraw);
// D11's rule for the weapon `me` holds, before the debounce. aimPoint: rocketAim for Tri-Rockets, else the target's
// planned position.
[[nodiscard]] bool wantsFire(const sim::WorldState& w, uint8_t me, uint8_t target, const Sight& s,
                             const BotSkillDef& skill, core::Vec3 aimPoint);

struct FireMemory {
    uint8_t heldPlans = 0;
    bool pressed = false;
};
// Held|Pressed once `want` has held reactionTicks plan ticks in a row (at once for 0); Released with charge 1 on the
// next call; else 0.
[[nodiscard]] uint8_t fireButtons(bool want, const BotSkillDef& skill, FireMemory& m, uint8_t& charge);

} // namespace kr::bots
