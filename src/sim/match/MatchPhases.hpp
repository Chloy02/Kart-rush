// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The combat tick's internals (M3; Step.hpp's stepWorld runs them in order): one tick's hits, collected as DamageEntry
// values and applied all at once (ADR-004's two phases), and the phase functions behind them. Each names the task that
// implements it; until then it is a stub. They are hot-path internals, as Phases.hpp's are: they assert the
// simulation's MXCSR rather than set it, so a test that calls one directly holds a core::ScopedSimFpState itself.
// Rule P1 keeps this header out of src/game.
#pragma once

#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Step.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/match/MatchRules.hpp"

#include <array>
#include <cstdint>
#include <span>

namespace kr::sim {

// One hit of `amount` HP on the seat `victim` from the seat `attacker`. An entry of amount 0 still names its attacker
// (a bump, a Stinger round that dithers to 0; I4). `lethal` wrecks the victim whatever its health (a Spike Ring, D8).
struct DamageEntry {
    uint8_t victim, attacker, amount;
    DamageCause cause;
    bool lethal;
};

// One tick's hits, in push order. Nothing reads health between the first push and applyDamage.
struct DamageList {
    std::array<DamageEntry, 128> items{};
    uint32_t count = 0, dropped = 0;
    // Appends e; when the list is full, drops e and counts it instead.
    void push(const DamageEntry& e)
    {
        if (count < items.size()) {
            items[count++] = e;
        } else {
            ++dropped;
        }
    }
};

// The rules a step runs under: *ctx.rules, or MatchRules{}'s defaults when it is null (a test's direct call).
inline constexpr MatchRules kDefaultMatchRules{};
[[nodiscard]] inline const MatchRules& rulesOf(const StepContext& ctx)
{
    return ctx.rules != nullptr ? *ctx.rules : kDefaultMatchRules;
}

// Phases 1-2 for a kart whose Spike Ring is on: h with topSpeed and boostTopSpeed times weaponDef(SpikeRing)'s
// speedScale and the six steerRadius entries times its steerScale, and nothing else changed (Task 5).
[[nodiscard]] HandlingDef spikedHandling(const HandlingDef& h);

// Phase 4b: the rams of this tick's touching pairs (resolveKartContacts' mask) and bumps (KartBump in tickEvents):
// spiked against plain, a lethal Ram entry on the plain kart; spiked against spiked, both ways; a bump, an amount-0
// entry both ways. Shields are applyDamage's to judge (Task 5).
void collectRams(const WorldState& w, uint32_t touchingPairs, std::span<const SimEvent> tickEvents, DamageList& out);

// Phase 5's first part, and ALL of the weapons' bookkeeping (I2; Task 1, implemented): for each live kart, in seat
// order, before matchOver only:
//   - a spent weapon (ammo 0) whose cooldown is 0 is cleared;
//   - with the cooldown at 0, a fire press uses the weapon. Tri-Rockets and Pocket Mines: ammo - 1, the cooldown set
//     to 15, then fireRocket or dropMine. Spike Ring: ammo 0 and the cooldown set to 360, so spikeActive. Stinger: it
//     starts, if its magazine is full;
//   - a firing Stinger, whatever the input, when its cooldown is 0: fireStingerRound with n = 120 - ammo, read before
//     the decrement (0 to 119); then ammo - 1 and the cooldown set to 3.
// A wrecked kart's weapon state is never touched. The per-weapon functions below never touch ammo or the cooldown.
void fireWeapons(const StepContext& ctx, WorldState& w, std::span<const InputCmd, kMaxKarts> inputs,
                 EventBuffer& events, DamageList& damage);

// Round `round` (0 to 119) of `seat`'s Stinger: lock the nearest live enemy in the cone, in range and in sight, and
// push one entry with the round's dithered amount, even an amount of 0 (D4, I4). No SimEvent (Task 4).
void fireStingerRound(const StepContext& ctx, const WorldState& w, uint8_t seat, uint8_t round, DamageList& damage);

// A Tri-Rocket from `seat`, an entity from its press tick, arming on the muzzle (D6); and a Pocket Mine dropped behind
// the kart. They only spawn: the bookkeeping is fireWeapons' (Task 3).
void fireRocket(WorldState& w, uint8_t seat, EventBuffer& events);
void dropMine(WorldState& w, uint8_t seat, EventBuffer& events);

// Phase 5c: every entry of the tick at once. Shielded and non-live victims are skipped; the top attacker is credited,
// a tie drawn from the sim's PCG; wrecks, scores, KartWrecked, then each wrecked kart's spawn (D9) (Task 6).
void applyDamage(const MatchRules& rules, const StepContext& ctx, WorldState& w, DamageList& damage,
                 EventBuffer& events);

// Phase 6, after the timers: respawns and void deaths (D12), skipped after matchOver (Task 6). Every tick, after the
// end too: an attack older than attackCreditTicks is cleared (review minor 1; this part is in the stub already).
void stepMatchFlow(const StepContext& ctx, WorldState& w, EventBuffer& events);

// Phase 6, last: pickups and LootPicked, skipped after matchOver (Task 7). Every tick, after the end too: a box whose
// ready tick has come is written as 0 (review minor 1; this part is in the stub already).
void stepLoot(const StepContext& ctx, WorldState& w, EventBuffer& events);

} // namespace kr::sim
