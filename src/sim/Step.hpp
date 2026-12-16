// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// One simulation tick (ADR-003): the phases of Phases.hpp joined into the phase-major step. Every phase runs for every
// live kart, in seat order, before the next phase starts, so no kart sees another's half-finished tick and the result
// is a property of the karts, not of their seats. Simulation (Simulation.hpp) is the facade that owns the state around
// it; the scenario runners, the gates and the tools that need a tick without the facade call stepWorld directly.
#pragma once

#include "sim/Events.hpp"
#include "sim/Phases.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/world/ArenaDef.hpp"

#include <span>

namespace kr::sim {

class PhysicsWorld;

// What a tick reads besides the state. The sweeper is borrowed and answers for the same arena as the world: the
// arena's own (makeArenaSweeper), or a test's or the control run's double. The world's wheelRadius, chassisRadius and
// chassisHalfLen are baked into it, so a HandlingDef with another value for any of them needs a new PhysicsWorld; the
// other handling fields are read live. The rules are borrowed too: nullptr is MatchRules{}'s defaults, combat off.
struct StepContext {
    const PhysicsWorld& world;
    const HandlingDef& handling;
    const ChassisSweeper& sweeper;
    const MatchRules* rules = nullptr; // M3 (D1)
};

// Puts k on a spawn point: at its position, rideHeight above its ground, facing its yaw, at rest (placeKart). The one
// shared way to put a kart on a spawn: the kill-height re-placement in stepWorld and a late join (Task 20) both use it.
// Pins the simulation's MXCSR for its duration (ADR-002 rule 4), because the position becomes sim state.
void placeAtSpawn(KartState& k, const HandlingDef& h, const SpawnPoint& s);

// One tick of w (ADR-003): w.tick == T becomes T + 1, with inputs[seat] as each seat's input for tick T. The phases:
//   1-2  driveKart, which rewrites a kart's flags whole, so it runs first;
//   3    applyArenaSweep;
//   4    resolveKartContacts;
//   5    fireTestLaunchers, then stepEntities, in the same tick, so a rocket fired at T despawns at T + 179;
//   6    the timers: boost, landing, stun, freeze, invuln and weaponCooldown count down by 1 and stop at 0; airTicks
//        counts the ticks with no wheel on the ground (the wheel bits of flags, not kGrounded) and stops at 65,535;
//        every pair cooldown counts down. Then the arena's features act (stepArenaFeatures, M6 D5-D6). Then a kart that
//        has fallen out (fellOut: below kEntityKillHeight, a strict <, or in a hazard, M6 D4) is re-placed with
//        placeAtSpawn at its seat's spawn from PhysicsWorld::spawns(). That is a boundary rule that keeps every
//        position inside the wire's range, not M3's respawn: no wreck, no delay and no event (Minor 10). Health,
//        wrecks and respawns come in M3.
//
// A live kart is active and Driving. Only live karts are driven, swept, paired, hit or timed; any other seat is left
// exactly as it was (an empty slot stays all-zero bytes), and its scratch is S1's: startPosition = position, no
// displacement, no contacts, not airborne.
//
// The events are appended to `events`, which the caller clears once per tick; at the end they are sorted canonically
// (EventBuffer::sortCanonical), so that the phases' push order never shows. They are stamped with w.tick, which is
// incremented after the last phase. If diag is given, the step zeroes it first and then fills it, so it holds this
// tick's counters, not a running total. Pins the simulation's MXCSR for its duration (ADR-002 rule 4).
//
// That is the step with combat off, M1's byte for byte (D1). With ctx.rules->combat, it is M3's combat tick instead
// (MatchPhases.hpp; the M3 plan's Architecture):
//   1-2  driveKart, on handlingFor's handling: spikedHandling for a kart whose Spike Ring is on, overdriveHandling for
//        one in Overdrive (M6);
//   3    applyArenaSweep;
//   4    resolveKartContacts, which reports the pairs touching this tick; 4b collectRams;
//   5    fireWeapons (no TestRocket: a press with no weapon is nothing), then stepEntities; every hit goes into one
//        DamageList; 5c applyDamage applies them all at once (ADR-004's two phases);
//   6    the timers and the arena's features as above; then stepMatchFlow (respawns, and void deaths: fellOut, so a
//        hazard too) and stepLoot. No re-placement at the kill height: a fallen kart is stepMatchFlow's (D12).
// Phases 4 and 5 push into a tick-local buffer that collectRams reads; applyDamage, stepMatchFlow and stepLoot push
// into `events` first, then the local buffer is appended, its dropped count included, so an overflow drops bumps and
// entity events, never a wreck or a pickup (review minor 3). Once matchOver, every input is neutral, rams, fire and
// damage are skipped and stepEntities gets no DamageList; stepMatchFlow and stepLoot still run every tick, for the
// clean-up of review minor 1. A kart that falls below the kill height after matchOver goes back to its seat's spawn,
// with no wreck, score or event (ruling R29), so that it never leaves the wire's range; so does one in a hazard (M6).
void stepWorld(const StepContext& ctx, WorldState& w, std::span<const InputCmd, kMaxKarts> inputs, EventBuffer& events,
               StepDiagnostics* diag = nullptr);

} // namespace kr::sim
