// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Combat decisions (M4 D10, D11): goals, targets, ADR-006's fire rules for M3's four weapons, and aim. Pure functions
// of the world and what the brain measured; poses come from BotPose.hpp. Task 4 owns this header in wave A: additions
// only. M6 Task 14 adds the rules for the Boomer, the Frost Blaster, Overdrive and the Sentry.
#pragma once

#include "bots/BotSkill.hpp"
#include "core/Vec3.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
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

// Candidates: live enemies with a finite distance, and not in Overdrive at the plan tick (M6: immune, and its touch is
// lethal); with sparesHumans, only bots (botMask) while any bot is one. The least distance wins, the lower seat on a
// tie; `current` stays unless the winner is at least 25% nearer.
[[nodiscard]] uint8_t chooseTarget(const sim::WorldState& w, uint8_t me, uint8_t botMask, const Sight& s,
                                   const BotSkillDef& skill, uint8_t current); // kNoSeat when none
// D10's "unarmed": no weapon, or a spent one that will clear (ammo 0, not the Spike Ring or Overdrive while it is on).
// The goal is a box only then, and only such a kart contends for one (Loot.cpp: a held weapon, even spent, blocks a
// pickup).
[[nodiscard]] bool unarmed(const sim::KartState& k);
// boxDistance: pathDistance from me to each loot point (+inf unreachable). Ties: the straight line, then the index.
// Skips a box not lootReady, and one that another live, unarmed kart is nearer to in a straight line. Straight lines
// are planar, from planned positions.
[[nodiscard]] int chooseBox(const sim::WorldState& w, uint8_t me, std::span<const core::Vec3> lootPoints,
                            std::span<const float> boxDistance); // -1 when none
// Where to point the kart for a Tri-Rocket at `target`, on planned poses: the intercept (6-tick wind-up at the muzzle,
// then 35 m/s along the forward plus the kart's velocity) or the planned position; then aimDraw x aimError sideways.
// For a kart holding the Frost Blaster, the same at its 45 m/s (M6).
[[nodiscard]] core::Vec3 rocketAim(const sim::KartState& me, const sim::KartState& target, const BotSkillDef& skill,
                                   float aimDraw);
// D11's rule for the weapon `me` holds, before the debounce. aimPoint: rocketAim for Tri-Rockets and the Frost
// Blaster, else the target's planned position. Ranges and cones are planar, from me's planned pose to aimPoint. False
// unless canFire, and at a target shielded or in Overdrive past the plan (both immune). Pocket Mines ignore `target`
// and `s`: they look at every live, unimmune enemy but the `spared` seats (bit s: seat s; easy's players, M4 FX1), with
// minesNeedPursuer false the naive rule, which is also what D11's mine-drop lever asks with a copy of the skill.
// M6 (Task 14): the Boomer, the target at least 8 m off and within 20 degrees, with no sight needed (a lob), and in
// reach, which only boomerCharge knows (the brain asks it: 0 is out of reach); the Frost Blaster, as Tri-Rockets;
// Overdrive, as the Spike Ring; the Sentry, the target within 20 m in a clear line.
[[nodiscard]] bool wantsFire(const sim::WorldState& w, uint8_t me, uint8_t target, const Sight& s,
                             const BotSkillDef& skill, core::Vec3 aimPoint, uint8_t spared = 0);

struct FireMemory {
    uint8_t heldPlans = 0;
    bool pressed = false;
    uint8_t blindPlans = 0; // calls left in which the state the brain reads cannot show its last press yet (D1)
    uint8_t charge = 0;     // M6: the ticks the button has been down, the press's included (FireEdges' count)
};
// A press at the plan tick would be taken (M6): ammo in hand, the cooldown out and the kart not frozen by then (D13:
// the sim ignores a frozen kart's fire). wantsFire's first test, and all that the brain's 10 s lever asks.
[[nodiscard]] bool canFire(const sim::KartState& k);
// The Boomer's hold (M6 D12): the least charge, 1-60, whose shell, released at the plan tick, lands at least as far
// ahead as aimPoint is, times (1 + aimDraw x aimError); 0 when no charge lands within the splash radius of it (out of
// reach: too near for a fast kart, or too far). The shell rides the 1.5 m muzzle through the 6-tick wind-up, then lobs
// boomerRange(charge) in sqrt(2R/g), keeping the kart's velocity. With leadsTarget (the lob correction) the kart goes
// on from where it is now to the launch, gaining speed at full throttle as the drive would; without (easy), it is taken
// as still on its planned pose.
[[nodiscard]] uint8_t boomerCharge(const sim::KartState& me, core::Vec3 aimPoint, const BotSkillDef& skill,
                                   const sim::HandlingDef& h, float aimDraw);
// Held|Pressed once `want` has held reactionTicks plan ticks in a row (at once for 0); Released with charge 1 on the
// next call; else 0. A press made for plan tick P is in no state the brain reads before it plans P + 13, so no press
// comes in the 12 calls after one: every weapon's sim would ignore it, and it would only cost the wire (D9).
// M6, the Boomer: with a `hold` of n >= 1 (boomerCharge, asked afresh each call), Held while fewer than n ticks are
// held, then Released with the ticks held as the charge, as FireEdges gives a player's; the 12 calls start again at
// the release, where the Boomer fires.
[[nodiscard]] uint8_t fireButtons(bool want, const BotSkillDef& skill, FireMemory& m, uint8_t& charge,
                                  uint8_t hold = 0);

} // namespace kr::bots
