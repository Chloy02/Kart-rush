// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/world/EntityStore.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <iterator>
#include <utility>

namespace kr::sim {

namespace {

constexpr int capFor(EntityClass cls)
{
    switch (cls) {
    case EntityClass::Projectile:
        return kMaxProjectilesPerOwner;
    case EntityClass::Trap:
        return kMaxTrapsPerOwner;
    case EntityClass::Deployable:
        return kMaxDeployablesPerOwner;
    }
    return 0;
}

// kindDef answers None and every unknown value with the all-zero row, and every real kind lives at least a tick, so a
// zero lifetime marks a kind that cannot be spawned. Reading it from the data keeps this right when M3 adds kinds.
bool isSpawnable(EntityKind kind)
{
    return kindDef(kind).lifetimeTicks != 0;
}

// The id bits above the slot: the owner and the low 16 bits of the tick. Two ids with the same prefix differ only by
// slot.
uint32_t idPrefix(uint32_t id)
{
    return id >> 8;
}

// 1 + the highest slot the owner holds among its live entities with this tick's id prefix, or 0 for the first. It
// counts every live entity, including one about to be evicted, so the new id never equals an id that was live a moment
// ago in the same tick.
uint8_t nextSlot(const WorldState& w, uint8_t owner)
{
    const uint32_t prefix = idPrefix(makeEntityId(owner, w.tick, 0).value);
    std::array<bool, 256> held{};
    int highest = -1;
    for (std::size_t i = 0; i < w.entityCount; ++i) {
        if (idPrefix(w.entities[i].id) == prefix) {
            const uint8_t slot = slotOf(EntityId{w.entities[i].id});
            held[slot] = true;
            highest = std::max(highest, int{slot});
        }
    }
    if (highest < 255) {
        return static_cast<uint8_t>(highest + 1);
    }
    // 256 spawns by one owner in one tick: the slot byte would wrap onto a live entity. At most 8 entities are live
    // per owner, so a free slot is always found; it is the lowest one, which keeps this deterministic.
    return static_cast<uint8_t>(std::distance(held.begin(), std::ranges::find(held, false)));
}

// The index of the owner's oldest live entity of the class: smallest spawnTick, then smallest slot. The tick compared
// is the full spawnTick, not the id's low 16 bits, so the order stays right across the 16-bit wrap.
std::optional<std::size_t> oldestOwned(const WorldState& w, uint8_t owner, EntityClass cls)
{
    std::optional<std::size_t> oldest;
    for (std::size_t i = 0; i < w.entityCount; ++i) {
        const EntityState& e = w.entities[i];
        if (e.ownerSeat != owner || kindDef(e.kind).cls != cls) {
            continue;
        }
        if (!oldest) {
            oldest = i;
            continue;
        }
        const EntityState& best = w.entities[*oldest];
        if (e.spawnTick < best.spawnTick ||
            (e.spawnTick == best.spawnTick && slotOf(EntityId{e.id}) < slotOf(EntityId{best.id}))) {
            oldest = i;
        }
    }
    return oldest;
}

// Closes the gap at `index`, zero-fills the slot the shift freed, and reports the removal as `why`.
void removeAt(WorldState& w, std::size_t index, EventBuffer& events, EventKind why)
{
    const EntityState gone = w.entities[index];
    EntityState* const base = w.entities.data();
    std::move(base + index + 1, base + w.entityCount, base + index);
    --w.entityCount;
    w.entities[w.entityCount] = EntityState{};
    events.push(SimEvent{w.tick, why, gone.ownerSeat, kNoSeat, 0, gone.id});
}

// The index of the first live entity whose id is not below `id`: where `id` is, or would be inserted.
std::size_t lowerBound(const WorldState& w, uint32_t id)
{
    const EntityState* const base = w.entities.data();
    const EntityState* const it = std::lower_bound(base, base + w.entityCount, id,
                                                   [](const EntityState& e, uint32_t value) { return e.id < value; });
    return static_cast<std::size_t>(it - base);
}

} // namespace

SpawnResult spawnEntity(WorldState& w, const SpawnRequest& r, EventBuffer& events)
{
    assert(w.entityCount <= kMaxEntities);
    if (!isSpawnable(r.kind) || r.ownerSeat >= kMaxKarts) {
        return {};
    }
    const EntityKindDef& def = kindDef(r.kind);

    const EntityId id = makeEntityId(r.ownerSeat, w.tick, nextSlot(w, r.ownerSeat));

    std::optional<std::size_t> victim;
    if (countOwned(w, r.ownerSeat, def.cls) >= capFor(def.cls)) {
        victim = oldestOwned(w, r.ownerSeat, def.cls);
    }
    // With the caps holding, a full array means every owner is at every cap, so the request's class is full and a
    // victim exists. A world that broke that must not be written past its end.
    if (!victim && w.entityCount >= kMaxEntities) {
        return {};
    }

    SpawnResult result{id, std::nullopt};
    if (victim) {
        result.evicted = EntityId{w.entities[*victim].id};
        removeAt(w, *victim, events, EventKind::EntityEvicted);
    }

    // Placed only now, since the eviction moved the entities behind its slot.
    const std::size_t at = lowerBound(w, id.value);
    EntityState* const base = w.entities.data();
    std::move_backward(base + at, base + w.entityCount, base + w.entityCount + 1);
    EntityState& e = w.entities[at];
    e = EntityState{};
    e.position = r.position;
    e.velocity = r.velocity;
    e.id = id.value;
    e.spawnTick = w.tick;
    e.ticksLeft = def.lifetimeTicks;
    e.aux = r.aux;
    e.kind = r.kind;
    e.ownerSeat = r.ownerSeat;
    ++w.entityCount;

    events.push(SimEvent{w.tick, EventKind::EntitySpawned, r.ownerSeat, kNoSeat, 0, id.value});
    return result;
}

void despawnEntity(WorldState& w, EntityId id, EventBuffer& events, EventKind why)
{
    const EntityState* found = findEntity(w, id);
    if (found != nullptr) {
        removeAt(w, static_cast<std::size_t>(found - w.entities.data()), events, why);
    }
}

const EntityState* findEntity(const WorldState& w, EntityId id)
{
    const std::size_t at = lowerBound(w, id.value);
    return (at < w.entityCount && w.entities[at].id == id.value) ? &w.entities[at] : nullptr;
}

EntityState* findEntity(WorldState& w, EntityId id)
{
    // The const overload does the search; the object is not const, so handing back a mutable pointer is sound.
    return const_cast<EntityState*>(findEntity(std::as_const(w), id));
}

int countOwned(const WorldState& w, uint8_t ownerSeat, EntityClass cls)
{
    int count = 0;
    for (std::size_t i = 0; i < w.entityCount; ++i) {
        const EntityState& e = w.entities[i];
        if (e.ownerSeat == ownerSeat && kindDef(e.kind).cls == cls) {
            ++count;
        }
    }
    return count;
}

} // namespace kr::sim
