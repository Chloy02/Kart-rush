// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Driving (M4 D8, D9): pure pursuit on the planned pose, speed control, reversing and stuck recovery, with coarse,
// held inputs. No navigation of its own: the brain gives it points. Task 3 owns this header in wave A: additions only.
// Task 3 may add to DriveMemory, for example the outputs already committed for the next 12 ticks, or a reverse/U-turn
// mode.
#pragma once

#include "bots/BotPose.hpp"
#include "bots/BotSkill.hpp"
#include "core/Vec3.hpp"
#include "sim/SimTypes.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"

#include <array>
#include <cstdint>

namespace kr::bots {

struct DriveTarget {
    core::Vec3 aim;            // the lookahead point, reachable in a straight line
    core::Vec3 then;           // the route's next point after aim (aim itself at the goal): the turn ahead
    float edgeDistance = 1e9f; // NavQuery::edgeDistance at the kart
    bool ram = false;          // Spike Ring charge: full throttle, no braking for the turn (the edge cap holds)
};

// Pursue: pure pursuit forward. Reverse: back to an aim close behind. UTurn: full lock forward round to an aim far
// behind, on the side chosen when it began, until the aim is within 60 degrees. Back (Task 6; review C1): an aim
// inside the circle that full lock drives at a standstill is out of reach going on, so a three-point turn: the other
// way with the opposite lock, which swings the nose (or, reversing, the tail) towards it, until it is in reach.
enum class DriveMode : uint8_t { Pursue, Reverse, UTurn, Back };

struct DriveMemory {
    bool seen = false;
    sim::Tick lastTick = 0; // stuck time counts world ticks, not calls
    uint16_t slowTicks = 0, recoverTicks = 0, sinceRecover = 0xFFFF;
    int8_t recoverSteer = 0;
    sim::InputCmd last{}; // the previous output (D9)
    // Task 3's additions (review I2). The throttles of the last 12 outputs, which run before this plan's: the speed
    // control predicts the plan tick's speed from them, where plannedPose holds today's. A ring; `outputs` counts the
    // real ones (fewer during the start-up plans).
    std::array<int8_t, kPlanAheadTicks> throttles{};
    uint8_t outputs = 0, nextSlot = 0;
    DriveMode mode = DriveMode::Pursue; // the hysteresis between pursuing, reversing and U-turning
    int8_t turnSteer = 0;               // the U-turn's lock
    // Task 6's additions: Back's plan ticks left and its throttle, and the recovery's throttle, the opposite of the
    // one that stuck.
    uint8_t backTicks = 0;
    int8_t backThrottle = 0, recoverThrottle = -127;
};

// Steer and throttle for the plan tick from `me` at state tick `tick` (12 ticks earlier); the buttons are 0. Call it
// once per plan tick, in order; a stuck recovery under way overrides the target. Start a respawned kart on a fresh m.
[[nodiscard]] sim::InputCmd drive(const sim::KartState& me, sim::Tick tick, const sim::HandlingDef& h,
                                  const BotSkillDef& skill, const DriveTarget& t, DriveMemory& m);
[[nodiscard]] int8_t coarseSteer(float wanted, int8_t last); // D9; wanted in [-1, 1]

// D8's lookahead distance, for the brain's choice of DriveTarget::aim: clamp(0.6 x speed, 5, 16) m, and at most 6 m
// within 3 m of an edge. speed is |PlannedPose::speed|.
[[nodiscard]] float lookahead(float speed, float edgeDistance);

} // namespace kr::bots
