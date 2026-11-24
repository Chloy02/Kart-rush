// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The entity store: how entities are born, found and removed inside WorldState (ADR-004). It owns the three things the
// wire and rollback depend on: ids that are stable across replays, per-owner caps that evict the oldest, and an array
// that is always compacted, sorted by id and zero beyond entityCount (the canonical empty slot, ADR-002 rule 1).
#pragma once

#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/WorldState.hpp"
#include "sim/world/EntityState.hpp"

#include <cstdint>
#include <optional>

namespace kr::sim {

// Live entities one seat may own at once, per class. The oldest is evicted for a new one that would exceed the cap.
// 8 seats x 8 = kMaxEntities, so a full array is always one in which every owner is at every cap.
inline constexpr int kMaxProjectilesPerOwner = 4, kMaxTrapsPerOwner = 3, kMaxDeployablesPerOwner = 1;
static_assert(kMaxKarts * (kMaxProjectilesPerOwner + kMaxTrapsPerOwner + kMaxDeployablesPerOwner) == kMaxEntities);

struct SpawnRequest {
    EntityKind kind{};
    uint8_t ownerSeat = 0;
    core::Vec3 position;
    core::Vec3 velocity;
    uint16_t aux = 0;
};

struct SpawnResult {
    EntityId id;
    std::optional<EntityId> evicted; // the owner's oldest entity of the class, when its cap was full
};

// Adds an entity at w.tick. Its id is makeEntityId(owner, w.tick, slot), where the slot is 1 + the highest slot among
// the owner's live entities with that owner and tick, or 0 when there are none: it is counted before any eviction, so
// an id is not reused within a tick even by the entity that evicts its holder, and it depends on nothing but the
// owner's own history, so a replay that differs in other seats' spawns gives the same id (ADR-004). (After more than
// 255 spawns by one owner in one tick the slot byte would wrap; the lowest slot no live entity holds is used instead.)
//
// When the owner's cap for the kind's class is full, the owner's oldest entity of that class (smallest spawnTick, then
// smallest slot) is removed first and EntityEvicted is emitted, then EntitySpawned: the events are in that order.
// The entity starts with ticksLeft = kindDef(kind).lifetimeTicks and spawnTick = w.tick.
//
// A request that names no kind (None, or a value no kind has) or a seat >= kMaxKarts spawns nothing and returns a
// default SpawnResult: such a slot would not be canonical. The sim's own phases never ask for one.
// The caps hold in every state this function produces, but the snapshot decoder does not check them (validWorld), so a
// client can hold a world that breaks them. A request with no victim then meets a full array: it spawns nothing and
// returns a default SpawnResult. It never writes past the array.
SpawnResult spawnEntity(WorldState& w, const SpawnRequest& r, EventBuffer& events);

// Removes the entity, re-compacts the array and zero-fills the freed tail slot, then emits one event of kind `why`
// (seatA = the owner, entity = the id) stamped w.tick. An id that is not live changes nothing and emits nothing.
void despawnEntity(WorldState& w, EntityId id, EventBuffer& events, EventKind why = EventKind::EntityDespawned);

// Binary search over entities[0, entityCount); nullptr when absent. The pointer is valid until the next spawn or
// despawn, which shift the array (a spawn at the owner's cap shifts it too, through its eviction). A phase that
// despawns while it iterates must iterate by index and not advance after a removal, because the next entity has moved
// into the slot, or collect the ids first and despawn them afterwards.
[[nodiscard]] EntityState* findEntity(WorldState& w, EntityId id);
[[nodiscard]] const EntityState* findEntity(const WorldState& w, EntityId id);

// How many live entities of the class the seat owns.
[[nodiscard]] int countOwned(const WorldState& w, uint8_t ownerSeat, EntityClass cls);

} // namespace kr::sim
