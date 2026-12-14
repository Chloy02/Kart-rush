// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Driving (M4 D8, D9): pure pursuit on the planned pose, speed control, reversing and stuck recovery, with coarse,
// held inputs. No navigation of its own: the brain gives it points. Task 3 owns this header in wave A: additions only.
// Task 3 may add to DriveMemory, for example the outputs already committed for the next 12 ticks, or a reverse/U-turn
// mode.
#pragma once

#include "bots/BotSkill.hpp"
#include "core/Vec3.hpp"
#include "sim/SimTypes.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"

#include <cstdint>

namespace kr::bots {

struct DriveTarget {
    core::Vec3 aim;            // the lookahead point, reachable in a straight line
    core::Vec3 then;           // the route's next point after aim (aim itself at the goal): the turn ahead
    float edgeDistance = 1e9f; // NavQuery::edgeDistance at the kart
    bool ram = false;          // Spike Ring charge: full throttle, no braking for the turn
};

struct DriveMemory {
    bool seen = false;
    sim::Tick lastTick = 0; // stuck time counts world ticks, not calls
    uint16_t slowTicks = 0, recoverTicks = 0, sinceRecover = 0xFFFF;
    int8_t recoverSteer = 0;
    sim::InputCmd last{}; // the previous output (D9)
};

// Steer and throttle for the plan tick from `me` at state tick `tick` (12 ticks earlier); the buttons are 0.
[[nodiscard]] sim::InputCmd drive(const sim::KartState& me, sim::Tick tick, const sim::HandlingDef& h,
                                  const BotSkillDef& skill, const DriveTarget& t, DriveMemory& m);
[[nodiscard]] int8_t coarseSteer(float wanted, int8_t last); // D9; wanted in [-1, 1]

} // namespace kr::bots
