// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/Simulation.hpp"

#include "core/FpEnv.hpp"
#include "core/Log.hpp"
#include "sim/Step.hpp"
#include "sim/world/PhysicsWorld.hpp"

#include <cassert>
#include <utility>

namespace kr::sim {

Simulation::Simulation(const ArenaDef& arena, const HandlingDef& handling, uint64_t matchSeed, MatchRules rules)
    : Simulation(std::make_shared<const PhysicsWorld>(arena, handling), handling, matchSeed, rules)
{
}

// emptyWorld pins the simulation's MXCSR for the state it builds, in the initialiser list, and the guard below covers
// the rest of the construction.
Simulation::Simulation(std::shared_ptr<const PhysicsWorld> world, const HandlingDef& handling, uint64_t matchSeed,
                       MatchRules rules)
    : world_(std::move(world)), handling_(handling), rules_(rules), state_(emptyWorld(matchSeed))
{
    const core::ScopedSimFpState fpState;
    assert(world_ != nullptr);
    arenaSweeper_ = makeArenaSweeper(*world_, handling_);
}

Simulation::~Simulation() = default;

WorldState& Simulation::state()
{
    return state_;
}

const WorldState& Simulation::state() const
{
    return state_;
}

const HandlingDef& Simulation::handling() const
{
    return handling_;
}

const PhysicsWorld* Simulation::physics() const
{
    return world_.get();
}

const MatchRules& Simulation::rules() const
{
    return rules_;
}

void Simulation::step(std::span<const InputCmd, kMaxKarts> inputs, EventBuffer& events, StepDiagnostics* diag)
{
    const ChassisSweeper& sweeper = injectedSweeper_ != nullptr ? *injectedSweeper_ : *arenaSweeper_;
    stepWorld(StepContext{*world_, handling_, sweeper, &rules_}, state_, inputs, events, diag);
}

void Simulation::advance(std::span<const InputCmd, kMaxKarts> inputs, EventBuffer& events, StepDiagnostics* diag)
{
    const core::ScopedSimFpState fpState;
    if (state_.tick % kQuantizeEveryTicks == 0 && quantizedAt_ != state_.tick) {
        applyQuantization(state_);
        quantizedAt_ = state_.tick;
    }
    step(inputs, events, diag);
}

QuantizedWorld Simulation::quantizeNow()
{
    const core::ScopedSimFpState fpState;
    assert(state_.tick % kQuantizeEveryTicks == 0);
    if (state_.tick % kQuantizeEveryTicks != 0) {
        // Applying it here would split this end from the clients, who quantise snapshot ticks and only those.
        KR_LOG_ERROR("quantizeNow at tick %u, which is not a snapshot tick: the state is left as it is",
                     static_cast<unsigned>(state_.tick));
        return quantize(state_);
    }
    if (quantizedAt_ == state_.tick) {
        return quantize(state_); // already quantised: never twice
    }
    const QuantizedWorld q = quantize(state_);
    dequantize(q, state_);
    quantizedAt_ = state_.tick;
    return q;
}

void Simulation::restore(const QuantizedWorld& q)
{
    const core::ScopedSimFpState fpState;
    dequantize(q, state_);
    quantizedAt_ = q.tick;
}

void Simulation::setSweeper(const ChassisSweeper* sweeper)
{
    injectedSweeper_ = sweeper;
}

} // namespace kr::sim
