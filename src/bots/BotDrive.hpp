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
#include "bots/NavGraph.hpp"
#include "core/Vec3.hpp"
#include "sim/SimTypes.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"

#include <array>
#include <cstdint>

namespace kr::bots {

struct DriveTarget {
    core::Vec3 aim;                   // the lookahead point, reachable in a straight line
    core::Vec3 then;                  // the route's next point after aim (aim itself at the goal): the turn ahead
    float edgeDistance = 1e9f;        // NavQuery::edgeDistance at the kart
    const NavGraph* ground = nullptr; // M6 FX1: the graph, when it has a ground map (NavGraph::hasGround)
    bool ram = false;                 // Spike Ring charge: full throttle, no braking for the turn (the edge cap holds)
};

// Pursue: pure pursuit forward. Reverse: back to an aim close behind. UTurn: full lock forward round to an aim far
// behind, on the side chosen when it began, until the aim is within 60 degrees. Back (Task 6; review C1): an aim
// inside the circle that full lock drives at a standstill is out of reach going on, so a three-point turn: the other
// way with the opposite lock, which swings the nose (or, reversing, the tail) towards it, until it is in reach.
// Turn (M6 FX1; only with a ground map): a three-point turn that keeps one sense of rotation, the nose towards the aim
// as it was when it began: forward legs on that lock, reverse legs on the other, each until its way runs onto lethal
// ground, the kart stops, or the leg is long enough; done when the aim is ahead and in reach.
enum class DriveMode : uint8_t { Pursue, Reverse, UTurn, Back, Turn };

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
    // M6 FX1's: Turn's plan ticks so far, and its leg's (the leg's way is backThrottle's, its lock turnSteer's).
    uint16_t turnTicks = 0;
    uint8_t legTicks = 0;
    bool legStraight = false, legCrawl = false; // a leg on no lock (out of a strip too narrow to turn in); at a crawl
};

// Steer and throttle for the plan tick from `me` at state tick `tick` (12 ticks earlier); the buttons are 0. Call it
// once per plan tick, in order; a stuck recovery under way overrides the target. Start a respawned kart on a fresh m.
// With a ground map on t.ground (M6 FX1; v1.2: ArenaDef::arenaDriving), the drive keeps off lethal ground: it
// slows near it, steers the pursuit off it, checks a U-turn's circle, a recovery's way and Back's before taking them,
// and turns to an aim behind with Turn instead of reversing to it (FX3: but for a box or a kart close by, which Back
// and Reverse reach where their way is clear; and a pursuit with no clear arc turns too). A wall that stops the kart
// before lethal ground leaves a way clear (FX3). Without one it drives exactly as M4's.
[[nodiscard]] sim::InputCmd drive(const sim::KartState& me, sim::Tick tick, const sim::HandlingDef& h,
                                  const BotSkillDef& skill, const DriveTarget& t, DriveMemory& m);
[[nodiscard]] int8_t coarseSteer(float wanted, int8_t last); // D9; wanted in [-1, 1]
// M6 FX3, with a ground map: a kart that has made no progress drives straight out, as a recovery on m, the longer of
// its ways on and back that keep off lethal ground and walls, when that is long enough. Returns the way: 1 on, -1 back,
// 0 none. FX6: given `from`, the clear way whose end lies farthest from it instead.
[[nodiscard]] float escape(const sim::KartState& me, const NavGraph& g, const sim::HandlingDef& h, DriveMemory& m,
                           const core::Vec3* from = nullptr);

// v1.2, with a ground map: whether a U-turn from p, on either lock at the drive's U-turn speed or more, runs its half
// circle clear of walls and lethal ground; false in a lane narrower than the turning circle (Lava Isle's outer road).
[[nodiscard]] bool uTurnRoom(const PlannedPose& p, const NavGraph& g, const sim::HandlingDef& h);

// D8's lookahead distance, for the brain's choice of DriveTarget::aim: clamp(0.6 x speed, 5, 16) m, and at most 6 m
// within 3 m of an edge. speed is |PlannedPose::speed|.
[[nodiscard]] float lookahead(float speed, float edgeDistance);

} // namespace kr::bots
