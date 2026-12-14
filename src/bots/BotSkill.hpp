// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The three difficulty levels as data (M4 D12): ADR-006's knobs, one row per level. Task 6 may retune the values to
// meet the soak and difficulty gates (D15, D16); the change is recorded in ADR-006.
#pragma once

#include "sim/tools/BotHook.hpp"

#include <cstdint>

namespace kr::bots {

struct BotSkillDef {
    uint8_t reactionTicks; // the fire rule must hold this many plan ticks in a row before the press
    float aimError;        // Tri-Rockets: the aim moves sideways by draw x aimError x distance (0.17: about 10 deg)
    bool leadsTarget;      // Tri-Rockets: the intercept (true), or the target's planned position
    float fireConeCos;     // Tri-Rockets: fire when cos(forward, aim) >= this
    float stingerRange;    // m: start the Stinger only within this (its lock reaches 30)
    bool minesNeedPursuer; // Pocket Mines: an enemy behind and closing (true), or any enemy within 15 m
    float spikeRange;      // m: the Spike Ring's trigger distance
    bool sparesHumans;     // target bots while any bot enemy is a candidate
    float cornerGrip;      // the share of HandlingDef::maxLateralAccel that the speed control plans turns with
};

//         reaction aimError leads fireConeCos         stingerRange minesNeedPursuer spikeRange sparesHumans cornerGrip
// Easy    45       0.35     no    0.93969262 (20 deg)  15           yes              25         yes          0.50
// Normal  6        0.087    yes   0.98480775 (10 deg)  22           no               12         no           0.70
// Hard    0        0.026    yes   0.99452190 (6 deg)   28           no               9          no           0.85
// Task 6's retune (D16): measured, the naive mine rule and a ring set off close in kill more, so the better levels
// have them; easy reacts 750 ms later, aims wider, and waits for a pursuer.
// Throws std::out_of_range for a value that names no level.
[[nodiscard]] const BotSkillDef& botSkill(sim::BotLevel level);

} // namespace kr::bots
