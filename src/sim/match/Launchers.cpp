// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tri-Rockets and Pocket Mines as entities (M3 Task 3). These only spawn: ammo and the cooldown are fireWeapons' (I2),
// and the flight, the fall and the hits are the entity phase's (world/EntityPhase.cpp), keyed on the entity kind.
#include "core/FpEnv.hpp"
#include "core/Quat.hpp"
#include "sim/match/MatchPhases.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/EntityStore.hpp"

#include <cassert>

namespace kr::sim {

// D6: an entity from its press tick, arming on the muzzle with aux = the wind-up. The owner's cap evicts its oldest
// projectile, so the spawn is never refused here.
void fireRocket(WorldState& w, uint8_t seat, EventBuffer& events)
{
    assert(core::simFpStateActive());
    SpawnRequest request;
    request.kind = EntityKind::Rocket;
    request.ownerSeat = seat;
    request.position = muzzle(w.karts[seat]);
    request.aux = weaponDef(WeaponKind::TriRockets).windupTicks;
    const EntityId id = spawnEntity(w, request, events).id;
    // SpawnRequest has no flags. A spawn that a broken world refuses (EntityStore.hpp) returns id 0, which could name
    // an older entity of seat 0: only a rocket born this tick is flagged.
    EntityState* const e = findEntity(w, id);
    if (e != nullptr && e->kind == EntityKind::Rocket && e->spawnTick == w.tick) {
        e->flags = kEntityArming;
    }
}

// Still, and not resting yet: the entity phase lets it fall until it first touches the arena. The drop point is not
// checked here, with no arena to ask: the entity phase, in this same tick, moves a mine dropped through a wall the
// tail touches back to the kart's side (stepMine; review I1).
void dropMine(WorldState& w, uint8_t seat, EventBuffer& events)
{
    assert(core::simFpStateActive());
    const KartState& k = w.karts[seat];
    SpawnRequest request;
    request.kind = EntityKind::Mine;
    request.ownerSeat = seat;
    request.position = k.position - core::rotate(k.orientation, core::Vec3{0.0f, 0.0f, 1.0f}) *
                                        weaponDef(WeaponKind::PocketMines).dropBehind;
    static_cast<void>(spawnEntity(w, request, events));
}

} // namespace kr::sim
