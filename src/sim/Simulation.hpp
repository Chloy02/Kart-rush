// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The facade that the server, the client, the tools and the tests drive: one world's state, its handling, and the
// physics world it runs in. Task 16 replaces the placeholder Simulation.cpp with the real step and adds the
// quantisation entry points here.
#pragma once

#include "sim/Events.hpp"
#include "sim/Phases.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"

#include <cstdint>
#include <memory>
#include <span>

namespace kr::sim {

struct ArenaDef;
class PhysicsWorld;

// One simulation. Not copyable, and used by one thread: the physics world is built and queried on one thread only
// (ADR-002). The state starts as emptyWorld(matchSeed). Every member that writes the state pins the simulation's
// MXCSR for its duration, whatever the calling thread's was (ADR-002 rule 4).
class Simulation {
  public:
    // Builds its own PhysicsWorld from the arena, on this thread.
    Simulation(const ArenaDef& arena, const HandlingDef& handling, uint64_t matchSeed = 1);
    // Shares a PhysicsWorld built earlier (tests, tools), which must be used on this thread only.
    Simulation(std::shared_ptr<const PhysicsWorld> world, const HandlingDef& handling, uint64_t matchSeed = 1);
    ~Simulation();

    Simulation(const Simulation&) = delete;
    Simulation& operator=(const Simulation&) = delete;

    [[nodiscard]] WorldState& state();
    [[nodiscard]] const WorldState& state() const;
    [[nodiscard]] const HandlingDef& handling() const;
    // nullptr in the placeholder, which has no physics.
    [[nodiscard]] const PhysicsWorld* physics() const;

    // One tick: state().tick == T becomes T + 1, with inputs[seat] as each seat's input for tick T. events receives the
    // tick's events (the placeholder emits none); diag, if given, receives the step's counters.
    void step(std::span<const InputCmd, kMaxKarts> inputs, EventBuffer& events, StepDiagnostics* diag = nullptr);
    // One tick as the server and the client run it (Task 16 adds the quantisation of snapshot ticks to step).
    void advance(std::span<const InputCmd, kMaxKarts> inputs, EventBuffer& events, StepDiagnostics* diag = nullptr);

  private:
    std::shared_ptr<const PhysicsWorld> world_;
    HandlingDef handling_;
    WorldState state_;
};

} // namespace kr::sim
