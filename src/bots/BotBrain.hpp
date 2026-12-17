// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// ADR-006's BotBrain::think (M4 D1, D2, D8-D12): one bot seat's driver, composing navigation, driving and combat. Its
// view is the server's WorldState plus what the request fixed. One per bot seat; not copyable; used by one thread.
#pragma once

#include "bots/BotCombat.hpp"
#include "bots/BotDrive.hpp"
#include "bots/BotPose.hpp"
#include "bots/BotSkill.hpp"
#include "bots/NavGraph.hpp"
#include "core/Vec3.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/tools/BotHook.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace kr::bots {

class BotBrain {
  public:
    BotBrain(std::shared_ptr<const NavGraph> graph, const sim::BotRequest& request);
    BotBrain(const BotBrain&) = delete;
    BotBrain& operator=(const BotBrain&) = delete;

    // The input for planTick, from the server's state 12 ticks earlier (D1, D2). Holds ScopedSimFpState. Neutral for
    // an inactive or wrecked seat, and once planTick >= matchTicks with combat on, but for the release that a press on
    // the call before still owes (a press is always released on the next plan tick).
    [[nodiscard]] sim::InputCmd think(const sim::WorldState& w, uint8_t seat, sim::Tick planTick);

    enum class Goal : uint8_t { None, Box, Target, Ram, Recover };
    [[nodiscard]] Goal goal() const;      // tests and debugging only
    [[nodiscard]] uint8_t target() const; // kNoSeat when none
    [[nodiscard]] int box() const;        // -1 when none
    [[nodiscard]] core::Vec3 aim() const; // the last think's DriveTarget::aim; tests and debugging only

  private:
    [[nodiscard]] sim::InputCmd idle();
    // D17's budget: fresh sight lines and nodes for the target and for one other kart in turn; the rest from memory.
    [[nodiscard]] Sight look(const sim::WorldState& w, uint8_t seat, core::Vec3 me, sim::Tick planTick);
    void refresh(uint8_t seat, core::Vec3 me, core::Vec3 them);
    // D8's lookahead on the route to `goal`: the goal itself in a clear line, else the farthest clear route point.
    // FX3: with `hold`, the aim of the last think holds while it is clear, ahead and not reached, unless the route has
    // gone past it or the goal is in sight.
    [[nodiscard]] DriveTarget route(const PlannedPose& me, core::Vec3 goal, uint16_t goalNode, bool goalClear,
                                    bool hold);
    // The loot point, at least `least` m from `me`, most nearly straight away from `from`: where a bot drives to get
    // clear of something.
    [[nodiscard]] int awayPoint(core::Vec3 me, core::Vec3 from, float least) const;
    // v1.2's lane discipline, with arena driving: in a lane narrower than a U-turn, when the way to the goal starts
    // behind the kart, the neighbour of my node most nearly ahead (not behind), to drive on through; -1 for none.
    [[nodiscard]] int laneExit(const PlannedPose& me, core::Vec3 goal, uint16_t goalNode, bool goalClear) const;

    NavQuery nav_; // the brain's own: Detour's query object is not thread-safe
    sim::HandlingDef handling_;
    sim::MatchRules rules_;
    uint64_t matchSeed_;
    uint8_t botMask_;
    const BotSkillDef* skill_;
    std::vector<core::Vec3> loot_;
    std::vector<uint16_t> lootNodes_;

    DriveMemory drive_;
    FireMemory fire_;
    Goal goal_ = Goal::None;
    uint8_t target_ = sim::kNoSeat;
    int box_ = -1;
    core::Vec3 aim_{}, then_{};
    Goal aimGoal_ = Goal::None; // FX3: the goal that aim_ was chosen for, and its kart or else its node
    int aimWhich_ = -1;
    uint16_t node_ = kNoNode;                          // mine: the last one found
    std::array<uint16_t, sim::kMaxKarts> seatNodes_{}; // every kart's, as last refreshed
    uint8_t clear_ = 0;                                // bit s: the sight line to seat s, as last refreshed
    uint8_t weapon_ = 0;                               // what was held at the last think
    sim::Tick weaponTick_ = 0;                         // when it was first held
    sim::Tick targetTick_ = 0;                         // FX3: when target_ last changed
    // Task 6: passing a near target off the nose, to turn on it from range; and leaving a spot with no progress.
    bool passing_ = false, leaving_ = false, progressSeen_ = false;
    uint8_t passTarget_ = sim::kNoSeat;
    int passPoint_ = 0, leavePoint_ = 0;
    sim::Tick passTick_ = 0, leaveTick_ = 0, progressTick_ = 0, loiterTick_ = 0;
    core::Vec3 progressFrom_{}, leaveFrom_{}, loiterFrom_{};
    core::Vec3 progressHeading_{}, backstopFrom_{}; // FX6: the heading at the last progress; the backstop's disc
    sim::Tick backstopTick_ = 0;
    bool room_ = true; // v1.2: room for a U-turn at the planned pose (uTurnRoom), with arena driving
};

} // namespace kr::bots
