// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The facade that the server, the client, the tools and the tests drive: one world's state, its handling and the
// physics world it runs in, with the step (Step.hpp) and the both-sides quantisation of snapshot ticks (ADR-004).
#pragma once

#include "sim/Events.hpp"
#include "sim/Phases.hpp"
#include "sim/Quantization.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/match/MatchRules.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>

namespace kr::sim {

struct ArenaDef;
class PhysicsWorld;

// A snapshot is taken on every second tick (30 Hz at 60 Hz), the even ones, and both ends quantise their live state
// on exactly those ticks.
inline constexpr Tick kQuantizeEveryTicks = 2;

// One simulation. Not copyable, and used by one thread: the physics world is built and queried on one thread only
// (ADR-002). The state starts as emptyWorld(matchSeed). Every member that writes the state pins the simulation's
// MXCSR for its duration, whatever the calling thread's was (ADR-002 rule 4).
//
// Quantise once per snapshot tick. The simulation remembers the tick its state was last quantised at: quantizeNow,
// advance and restore set it, and advance never quantises a tick that is marked, so a state that came out of a
// snapshot is not quantised a second time (quantize(dequantize(q)) is not always q; see Quantization.hpp). The mark
// belongs to the tick number, not to the bytes: a caller that writes state() at a marked tick owns the consequences,
// and so does one that changes state().tick.
class Simulation {
  public:
    // Builds its own PhysicsWorld from the arena, on this thread. Every tick runs under `rules`: the defaults are
    // combat off, M1's step (D1).
    Simulation(const ArenaDef& arena, const HandlingDef& handling, uint64_t matchSeed = 1, MatchRules rules = {});
    // Shares a PhysicsWorld built earlier (tests, tools), which must not be null and must be used on this thread only.
    // The world's wheelRadius, chassisRadius and chassisHalfLen are baked into it, so `handling` must carry the values
    // the world was built with.
    // The simulation keeps the pointer for its own lifetime: the arena sweeper borrows the world.
    Simulation(std::shared_ptr<const PhysicsWorld> world, const HandlingDef& handling, uint64_t matchSeed = 1,
               MatchRules rules = {});
    ~Simulation();

    Simulation(const Simulation&) = delete;
    Simulation& operator=(const Simulation&) = delete;

    [[nodiscard]] WorldState& state();
    [[nodiscard]] const WorldState& state() const;
    [[nodiscard]] const HandlingDef& handling() const;
    [[nodiscard]] const PhysicsWorld* physics() const;
    [[nodiscard]] const MatchRules& rules() const;

    // One tick of stepWorld (Step.hpp) on the state, with no quantisation: state().tick == T becomes T + 1, with
    // inputs[seat] as each seat's input for tick T. The events are appended to `events`, sorted, and the caller clears
    // the buffer once per tick and reads its `dropped` first; diag, if given, receives this tick's counters.
    void step(std::span<const InputCmd, kMaxKarts> inputs, EventBuffer& events, StepDiagnostics* diag = nullptr);
    // One tick as the server and the client run it: on an even tick that is not yet marked as quantised, the state is
    // quantised first (applyQuantization), then the tick is stepped. A client that restored a snapshot at S, or a
    // server that called quantizeNow at S, has S marked, so neither quantises it again.
    void advance(std::span<const InputCmd, kMaxKarts> inputs, EventBuffer& events, StepDiagnostics* diag = nullptr);

    // The server's snapshot source. Even ticks only: quantise the state, make the live state what the clients will
    // decode (dequantize), and mark this tick as quantised. Returns the quantised world the snapshot carries, which a
    // client's restore() turns back into the very same state. Call it once per snapshot tick, before advance; a caller
    // that only needs the tick marked (the client's replay) may discard the result. On a tick that is already marked it
    // applies nothing and only reports the state as quantised again, which in the tie case of Quantization.hpp is not
    // the code that was sent. An odd tick is a bug: it asserts in a debug build. A release build logs an error and
    // leaves the state unapplied, and returns the quantisation of that state, so a snapshot built from it would not be
    // the state the server goes on from, and every client would mismatch.
    QuantizedWorld quantizeNow();
    // The client's snapshot entry: the state becomes dequantize(q), marked as quantised at q.tick, so that the next
    // advance does not quantise it again. q must be a decoder's output: restore validates nothing.
    void restore(const QuantizedWorld& q);

    // Where phase 3 and the pair separations sweep: nullptr, the default, is the arena's own sweeper. Task 19's control
    // run injects its mutant here. The sweeper is borrowed and must outlive its use, and answer for this world's arena.
    void setSweeper(const ChassisSweeper* sweeper);

  private:
    // world_ comes before the sweeper that borrows it, so the sweeper is destroyed first.
    std::shared_ptr<const PhysicsWorld> world_;
    HandlingDef handling_;
    MatchRules rules_;
    std::unique_ptr<ChassisSweeper> arenaSweeper_;
    const ChassisSweeper* injectedSweeper_ = nullptr;
    WorldState state_;
    std::optional<Tick> quantizedAt_; // the tick the state was last quantised at (or restored at)
};

} // namespace kr::sim
