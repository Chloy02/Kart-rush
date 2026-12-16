// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The bots' test rig (M4 Task 1; M6 Task 9 adds the arena argument, Proving Grounds by default): Proving Grounds'
// shared graph, bots made directly on an arena's shared graph, and a Simulation whose seats are driven the way
// MatchServer drives its brains, 12 ticks ahead, without a server, a transport or a clock. A test includes it as
// "bots/BotRig.hpp".
//
// No TEST_CASE lives here (see MathTestSupport.hpp: each ctest test runs one file's cases).
#pragma once

#include "bots/BotBrain.hpp"
#include "bots/BotFactory.hpp"
#include "bots/BotPose.hpp"
#include "bots/NavGraph.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/tools/BotHook.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <stdexcept>
#include <utility>

namespace kr::test {

// Combat on, for a match of matchSeconds.
[[nodiscard]] inline sim::MatchRules botCombatRules(int matchSeconds = 180)
{
    sim::MatchRules rules;
    rules.combat = true;
    rules.matchTicks = static_cast<uint32_t>(matchSeconds) * sim::kTickHz;
    return rules;
}

// Proving Grounds' graph: bots::sharedNavGraph(provingGrounds(), HandlingDef{}), so the rig's bots and any factory's
// share one build per process. Empty under Task 1's stub.
[[nodiscard]] inline std::shared_ptr<const bots::NavGraph> provingGroundsNav()
{
    return bots::sharedNavGraph(sim::provingGrounds(), sim::HandlingDef{});
}

// A bot made directly on the arena's shared graph (provingGroundsNav() by default), with the default handling: the
// driver botFactory() would make for the same request.
[[nodiscard]] inline sim::SeatDriver makeBot(uint8_t seat, sim::BotLevel level, uint8_t botMask,
                                             const sim::MatchRules& rules, uint64_t matchSeed = 1,
                                             const sim::ArenaDef& arena = sim::provingGrounds())
{
    sim::BotRequest request;
    request.arena = &arena;
    request.rules = rules;
    request.matchSeed = matchSeed;
    request.seat = seat;
    request.botMask = botMask;
    request.level = level;
    return bots::BotDriver{std::make_shared<bots::BotBrain>(bots::sharedNavGraph(arena, sim::HandlingDef{}), request)};
}

// A Simulation on provingGroundsWorld() (tests/sim/SimHarness.hpp), or on its own PhysicsWorld of another arena,
// stepped with Simulation::advance, with each seat's driver called in MatchServer's order: when the run starts, ticks
// 0-11 from the start state; then, before tick S, S + 12 from the state at S. A seat without a driver gets neutral
// input. The drivers' inputs run as given: the server would canonicalise them (net::canonicalInput), which leaves a
// legal bot's inputs unchanged. Not copyable; one thread.
class BotRig {
  public:
    explicit BotRig(sim::MatchRules rules = botCombatRules(), uint64_t matchSeed = 1)
        : sim_(provingGroundsWorld(), sim::HandlingDef{}, matchSeed, rules)
    {
    }
    // On another arena: the Simulation builds that arena's PhysicsWorld on this thread.
    explicit BotRig(const sim::ArenaDef& arena, sim::MatchRules rules = botCombatRules(), uint64_t matchSeed = 1)
        : sim_(arena, sim::HandlingDef{}, matchSeed, rules)
    {
    }

    [[nodiscard]] sim::WorldState& state() { return sim_.state(); }

    // placeKart at ground + rideHeight.
    void place(uint8_t seat, core::Vec3 ground, float yawRad, float speed = 0.0f)
    {
        const sim::HandlingDef& h = sim_.handling();
        sim::placeKart(sim_.state().karts.at(seat), h, ground + core::Vec3{0.0f, sim::rideHeight(h), 0.0f}, yawRad,
                       speed);
    }

    // Before the first run(): a driver set later would have no plans for its first 12 ticks.
    void setDriver(uint8_t seat, sim::SeatDriver driver)
    {
        if (started_) {
            throw std::logic_error("BotRig::setDriver after the first run()");
        }
        drivers_.at(seat) = std::move(driver);
    }

    // `ticks` ticks; onTick, if given, sees the state after each one and that tick's events.
    void run(int ticks, const std::function<void(const sim::WorldState&, std::span<const sim::SimEvent>)>& onTick = {})
    {
        if (!started_) {
            started_ = true;
            const sim::Tick first = sim_.state().tick;
            for (std::size_t seat = 0; seat < drivers_.size(); ++seat) {
                for (int ahead = 0; ahead < bots::kPlanAheadTicks; ++ahead) {
                    plan(seat, first + static_cast<sim::Tick>(ahead));
                }
            }
        }
        sim::EventBuffer events;
        for (int i = 0; i < ticks; ++i) {
            const sim::Tick s = sim_.state().tick;
            for (std::size_t seat = 0; seat < drivers_.size(); ++seat) {
                plan(seat, s + static_cast<sim::Tick>(bots::kPlanAheadTicks));
            }
            for (std::size_t seat = 0; seat < drivers_.size(); ++seat) {
                last_[seat] = planned_[seat][s % kSlots];
            }
            events.clear();
            sim_.advance(last_, events);
            if (onTick) {
                onTick(sim_.state(), events.view());
            }
        }
    }

    // The inputs the latest tick ran on.
    [[nodiscard]] const std::array<sim::InputCmd, sim::kMaxKarts>& lastInputs() const { return last_; }

  private:
    // Plans for ticks S to S + 12 are held at once.
    static constexpr sim::Tick kSlots = bots::kPlanAheadTicks + 1;

    void plan(std::size_t seat, sim::Tick planTick)
    {
        if (drivers_[seat]) {
            planned_[seat][planTick % kSlots] = drivers_[seat](sim_.state(), static_cast<uint8_t>(seat), planTick);
        }
    }

    sim::Simulation sim_;
    std::array<sim::SeatDriver, sim::kMaxKarts> drivers_{};
    std::array<std::array<sim::InputCmd, kSlots>, sim::kMaxKarts> planned_{};
    std::array<sim::InputCmd, sim::kMaxKarts> last_{};
    bool started_ = false;
};

} // namespace kr::test
