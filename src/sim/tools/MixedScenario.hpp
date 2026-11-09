// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// S1's mixed scenario as a starting world: eight karts at 8 m/s on one of the proving grounds' two sites, with bouncing
// entities around them. The sim's scenarios, determinism gates and benchmarks all start here, and ScriptedDriver
// (ScriptedDriver.hpp) drives its karts.
#pragma once

#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/tools/ScriptedDriver.hpp"

namespace kr::sim {

struct MixedScenarioOptions {
    Site site = Site::Deck;
    int entities = 20;       // clamped to [0, kMaxEntities]
    bool bypassCaps = false; // the stress load: see setupMixedScenario
};

// Fills w with the scenario. w should come from emptyWorld(); its karts are replaced and its entities discarded, so
// calling it twice gives the same world as calling it once. It leaves the tick, the RNG and the pair cooldowns alone,
// so "the same world on a second call" holds only at tick 0: the non-stress bouncers spawn at w.tick (and carry it in
// their ids), and the stress ones always at tick 0. Pins the simulation's MXCSR for its duration (ADR-002 rule 4).
//
// Karts: S1 setupMixed's eight positions and yaws for the site, at 8 m/s.
//   Open: S1's spawn grid, on the floor. Deck: two rows of four on the bridge deck, facing each other in pairs.
//
// Entities, spawned at w.tick through the entity store, so the caps hold:
//   - the first min(entities, 32) are TestBouncers, owner e % 8, with S1's seeded positions and velocities;
//   - the next 24 are TestMines (three per owner), then the last 8 TestTurrets (one per owner), so that 64 =
//     32 + 24 + 8 keeps every per-owner cap (4 projectiles, 3 traps, 1 deployable). They stand still on the ground in
//     a row, off the herding paths: on the Open site at z = +40, x from -160 to -80; on the Deck site at z = -20, x
//     from 21 to 99, which is 20 m from the deck's centre line, 17 m from its edge and 3 m below it.
//
// Every entity of every kind gets ticksLeft = 65535, so that nothing expires during a benchmark.
//
// bypassCaps is the stress scenario only, and it overrides `entities`: it writes S1's 64-entity load, 64 TestBouncers
// straight into the WorldState (not through the store) with owner e % 8, spawn tick 0 and slot e / 8, from the same
// seeded draws, in id order. That is eight projectiles per owner, which the caps make unreachable in play, so a world
// made this way is for stepping and timing only: do not spawn into it.
void setupMixedScenario(WorldState& w, const HandlingDef& h, const MixedScenarioOptions& o);

} // namespace kr::sim
