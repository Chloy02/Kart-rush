// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Frost Blaster's shot (M6 D12, D13), and the arming spawn it shares with the Boomer's shell. These only spawn: the
// bookkeeping is fireWeapons', the flight and the hit are the entity phase's (world/EntityPhase.cpp), and the freeze
// and the shatter are applyDamage's.
#include "core/FpEnv.hpp"
#include "sim/match/MatchPhases.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/EntityStore.hpp"

#include <cassert>
#include <cstdint>

namespace kr::sim {

// M3's D6 for any weapon projectile: an entity of `kind` from its fire tick, arming on `seat`'s muzzle with `aux`
// (the wind-up in its low byte). The owner's cap evicts its oldest projectile, so the spawn is never refused here.
// Boomer.cpp declares it again: MatchPhases.hpp is Task 1's contract header.
void spawnArmingProjectile(WorldState& w, uint8_t seat, EntityKind kind, uint16_t aux, EventBuffer& events)
{
    assert(core::simFpStateActive());
    SpawnRequest request;
    request.kind = kind;
    request.ownerSeat = seat;
    request.position = muzzle(w.karts[seat]);
    request.aux = aux;
    const EntityId id = spawnEntity(w, request, events).id;
    // As fireRocket: a refused spawn returns id 0, which could name an older entity of seat 0, so only one of this
    // kind born this tick is flagged.
    EntityState* const e = findEntity(w, id);
    if (e != nullptr && e->kind == kind && e->spawnTick == w.tick) {
        e->flags = kEntityArming;
    }
}

void fireFrost(WorldState& w, uint8_t seat, EventBuffer& events)
{
    spawnArmingProjectile(w, seat, EntityKind::FrostShot, weaponDef(WeaponKind::FrostBlaster).windupTicks, events);
}

} // namespace kr::sim
