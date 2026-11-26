// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The phases of one simulation tick (ADR-003), one declaration each: Task 3 and Tasks 10 to 13 define them, and Task
// 16's step runs them phase-major, every live kart through one phase before the next phase starts. They are hot-path
// internals: they assert the simulation's MXCSR rather than set it, so a test that calls one directly holds a
// core::ScopedSimFpState itself.
#pragma once

#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <span>

namespace kr::sim {

class PhysicsWorld;
struct DamageList; // sim/match/MatchPhases.hpp

// What one kart's earlier phases hand to the later ones within a tick.
struct KartScratch {
    core::Vec3 startPosition;
    core::Vec3 displacement;
    uint8_t wheelContacts = 0;
    bool wasAirborne = false;
};

// One arena contact of a chassis sweep: the arena's surface normal, and the body and sub-shape it belongs to.
struct SweepContact {
    core::Vec3 normal;
    uint32_t body = 0;
    uint32_t subShape = 0;
};

inline constexpr int kMaxSweepContacts = 8;

// Where a swept chassis ended up, and what it touched on the way, in the sweep's sorted order.
struct SweepResult {
    core::Vec3 position;
    std::array<SweepContact, kMaxSweepContacts> contacts{};
    int contactCount = 0;
    int hitOverflow = 0; // query hits beyond the 48-hit cap, summed over this sweep's casts and recovery passes
};

// Sweeps a chassis through the arena: phase 3, and the swept separations of phase 4. An interface so that tests, and
// Task 19's control run, can inject a double.
class ChassisSweeper {
  public:
    virtual ~ChassisSweeper() = default;
    [[nodiscard]] virtual SweepResult sweep(core::Vec3 from, core::Quat rotation, core::Vec3 displacement) const = 0;
};

// Counters for one step, for tests and tools. Never part of the state, never hashed.
struct StepDiagnostics {
    uint32_t kartContacts = 0, bumps = 0, tunnelFixes = 0, hitOverflow = 0;
    float maxPairPenetrationAfter = 0;
};

// Phases 1 and 2: suspension, drive, steering and grip (Task 10).
void driveKart(const PhysicsWorld& world, const HandlingDef& h, KartState& kart, InputCmd cmd, KartScratch& scratch,
               StepDiagnostics& diag);

// Phase 3: the chassis sweep against the arena, our own collide-and-slide (Task 11).
[[nodiscard]] std::unique_ptr<ChassisSweeper> makeArenaSweeper(const PhysicsWorld& world, const HandlingDef& h);
void applyArenaSweep(const ChassisSweeper& sweeper, const HandlingDef& h, KartState& kart, const KartScratch& scratch,
                     StepDiagnostics& diag);

// The response to a sweep's arena contacts: sliding along walls, and the impact response when asked (Task 3).
void respondToArenaContacts(const HandlingDef& h, KartState& kart, const SweepResult& sweep, bool impactResponse);

// Phase 4: kart against kart, Jacobi, with scripted bumps and swept separations (Task 12). M3: if touchingPairs is
// given, it receives the pairs whose capsules touch after the resolution, one bit per pair i < j in M1's pair order,
// (0,1) as bit 0 to (6,7) as bit 27, whatever the bump cooldown (D8; M3 Task 5 fills it).
void resolveKartContacts(const HandlingDef& h, WorldState& w, std::span<const KartScratch, kMaxKarts> scratch,
                         const ChassisSweeper& sweeper, EventBuffer& events, StepDiagnostics& diag,
                         uint32_t* touchingPairs = nullptr);

// Phase 5: fire presses spawn test entities, then every entity moves and collides (Task 13).
void fireTestLaunchers(WorldState& w, std::span<const InputCmd, kMaxKarts> inputs, EventBuffer& events);
// M3: the weapons' kinds (Rocket, Mine) push their hits into `damage` when it is given; with it null (combat off, or
// after the end) they still fly, fall and rest (M3 Task 3).
void stepEntities(const PhysicsWorld& world, const HandlingDef& h, WorldState& w,
                  std::span<const KartScratch, kMaxKarts> scratch, EventBuffer& events, StepDiagnostics& diag,
                  DamageList* damage = nullptr);

} // namespace kr::sim
