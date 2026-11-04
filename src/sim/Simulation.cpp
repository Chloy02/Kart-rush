// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// PLACEHOLDER (M1 Task 1a), replaced in Task 16. Just enough motion for the walking skeleton's end-to-end test: no
// physics world, no arena, no events. No test may depend on these kinematics.
#include "sim/Simulation.hpp"

#include "core/FpEnv.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"

#include <cstddef>
#include <utility>

namespace kr::sim {

namespace {

// m/s² at full throttle.
constexpr float kPlaceholderAccel = 10.0f;

} // namespace

Simulation::Simulation(const ArenaDef& /*arena*/, const HandlingDef& handling, uint64_t matchSeed)
    : Simulation(std::shared_ptr<const PhysicsWorld>{}, handling, matchSeed)
{
}

// emptyWorld pins the simulation's MXCSR while it builds the state.
Simulation::Simulation(std::shared_ptr<const PhysicsWorld> world, const HandlingDef& handling, uint64_t matchSeed)
    : world_(std::move(world)), handling_(handling), state_(emptyWorld(matchSeed))
{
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

void Simulation::step(std::span<const InputCmd, kMaxKarts> inputs, EventBuffer& /*events*/, StepDiagnostics* /*diag*/)
{
    const core::ScopedSimFpState fpState;
    for (std::size_t seat = 0; seat < state_.karts.size(); ++seat) {
        KartState& kart = state_.karts[seat];
        if (kart.active == 0) {
            continue;
        }
        const core::Vec3 forward = core::rotate(kart.orientation, core::Vec3{0.0f, 0.0f, 1.0f});
        const float accel = static_cast<float>(inputs[seat].throttle) / 127.0f * kPlaceholderAccel;
        kart.velocity += forward * (accel * kDt);
        kart.position += kart.velocity * kDt;
    }
    ++state_.tick;
}

void Simulation::advance(std::span<const InputCmd, kMaxKarts> inputs, EventBuffer& events, StepDiagnostics* diag)
{
    step(inputs, events, diag);
}

} // namespace kr::sim
