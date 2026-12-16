// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The entity store (Task 4): ids that survive a replay, the per-owner caps with oldest-first eviction, and an entity
// array that stays compacted, sorted and canonical (all-zero beyond entityCount) through every spawn and despawn.
#include "sim/world/EntityStore.hpp"

#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/world/EntityState.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <span>
#include <type_traits>
#include <vector>

using namespace kr::sim;
using kr::core::Vec3;

namespace {

constexpr uint64_t kSeed = 0x4B52;

template <typename T> bool allZeroBytes(const T& value)
{
    static_assert(std::is_trivially_copyable_v<T>);
    return std::ranges::all_of(std::as_bytes(std::span<const T, 1>{&value, 1}),
                               [](std::byte b) { return b == std::byte{0}; });
}

template <typename T> bool sameBytes(const T& a, const T& b)
{
    static_assert(std::is_trivially_copyable_v<T>);
    return std::ranges::equal(std::as_bytes(std::span<const T, 1>{&a, 1}), std::as_bytes(std::span<const T, 1>{&b, 1}));
}

SpawnRequest request(EntityKind kind, uint8_t owner)
{
    SpawnRequest r;
    r.kind = kind;
    r.ownerSeat = owner;
    return r;
}

// Spawns at `tick`: the world's tick is what the store stamps, so a case moves it as the simulation would.
SpawnResult spawnAt(WorldState& w, Tick tick, EntityKind kind, uint8_t owner, EventBuffer& events)
{
    w.tick = tick;
    return spawnEntity(w, request(kind, owner), events);
}

// The store's whole contract for the array: live entities fill [0, entityCount) in strictly ascending id order, and
// every slot from entityCount on is the canonical empty slot, all-zero bytes.
bool arrayIsCanonical(const WorldState& w)
{
    if (w.entityCount > kMaxEntities) {
        return false;
    }
    for (std::size_t i = 0; i < w.entityCount; ++i) {
        if (w.entities[i].kind == EntityKind::None || (i > 0 && w.entities[i - 1].id >= w.entities[i].id)) {
            return false;
        }
    }
    for (std::size_t i = w.entityCount; i < kMaxEntities; ++i) {
        if (!allZeroBytes(w.entities[i])) {
            return false;
        }
    }
    return true;
}

std::vector<uint32_t> liveIds(const WorldState& w)
{
    std::vector<uint32_t> ids;
    for (std::size_t i = 0; i < w.entityCount; ++i) {
        ids.push_back(w.entities[i].id);
    }
    return ids;
}

// The events pushed so far, in push order: the order is part of the contract (an eviction precedes its spawn).
std::vector<EventKind> eventKinds(const EventBuffer& events)
{
    std::vector<EventKind> kinds;
    for (const SimEvent& e : events.view()) {
        kinds.push_back(e.kind);
    }
    return kinds;
}

} // namespace

TEST_SUITE("sim/entities") {
TEST_CASE("a spawn stamps the entity from the request and its kind, and emits EntitySpawned")
{
    WorldState w = emptyWorld(kSeed);
    EventBuffer events;
    SpawnRequest r = request(EntityKind::TestBouncer, 5);
    r.position = {1.0f, 2.0f, 3.0f};
    r.velocity = {-4.0f, 0.5f, 6.0f};
    r.aux = 0xBEEF;
    w.tick = 70000; // past 16 bits: the id keeps the low 16, the entity keeps the whole tick

    const SpawnResult result = spawnEntity(w, r, events);

    CHECK(result.id == makeEntityId(5, 70000, 0));
    CHECK_FALSE(result.evicted.has_value());
    REQUIRE(w.entityCount == 1);
    const EntityState& e = w.entities[0];
    CHECK(e.id == result.id.value);
    CHECK(e.kind == EntityKind::TestBouncer);
    CHECK(e.ownerSeat == 5);
    CHECK(e.spawnTick == 70000);
    CHECK(e.ticksLeft == 600);
    CHECK(e.aux == 0xBEEF);
    CHECK((e.bounces == 0 && e.flags == 0));
    CHECK((e.position.x == 1.0f && e.position.y == 2.0f && e.position.z == 3.0f));
    CHECK((e.velocity.x == -4.0f && e.velocity.y == 0.5f && e.velocity.z == 6.0f));
    REQUIRE(events.count == 1);
    CHECK(events.items[0] == SimEvent{70000, EventKind::EntitySpawned, 5, kNoSeat, 0, result.id.value});
    CHECK(arrayIsCanonical(w));
}

TEST_CASE("ids count up within a tick, and a despawn re-compacts the array and zero-fills the freed slot")
{
    WorldState w = emptyWorld(kSeed);
    EventBuffer events;

    const SpawnResult first = spawnAt(w, 100, EntityKind::TestRocket, 3, events);
    const SpawnResult second = spawnAt(w, 100, EntityKind::TestRocket, 3, events);

    CHECK(first.id == makeEntityId(3, 100, 0));
    CHECK(second.id == makeEntityId(3, 100, 1));
    CHECK(first.id < second.id);
    REQUIRE(w.entityCount == 2);
    CHECK(w.entities[0].id == first.id.value);
    CHECK(w.entities[1].id == second.id.value);

    despawnEntity(w, first.id, events);

    REQUIRE(w.entityCount == 1);
    CHECK(w.entities[0].id == second.id.value);
    CHECK(arrayIsCanonical(w));
    for (std::size_t i = w.entityCount; i < kMaxEntities; ++i) {
        CHECK(allZeroBytes(w.entities[i]));
    }
}

TEST_CASE("entities of several owners and ticks are inserted in id order, wherever they arrive")
{
    WorldState w = emptyWorld(kSeed);
    EventBuffer events;

    spawnAt(w, 50, EntityKind::TestMine, 4, events);
    spawnAt(w, 30, EntityKind::TestRocket, 6, events);
    spawnAt(w, 40, EntityKind::TestRocket, 1, events);
    spawnAt(w, 60, EntityKind::TestTurret, 1, events);
    spawnAt(w, 10, EntityKind::TestRocket, 4, events);

    CHECK(w.entityCount == 5);
    CHECK(arrayIsCanonical(w));
    CHECK(ownerOf(EntityId{w.entities[0].id}) == 1);
    CHECK(ownerOf(EntityId{w.entities[4].id}) == 6);
}

TEST_CASE("an entity inserted before a live one starts with bounces and flags 0, and the live one keeps its own")
{
    WorldState w = emptyWorld(kSeed);
    EventBuffer events;
    const SpawnResult later = spawnAt(w, 30, EntityKind::TestRocket, 6, events);
    EntityState* const live = findEntity(w, later.id);
    REQUIRE(live != nullptr);
    // What Task 13 will do to an entity as it flies: the insertion below shifts this one up a slot, leaving a copy of
    // it behind in the slot the new entity takes, so any field the spawn does not set would be inherited.
    live->bounces = 3;
    live->flags = 0xFF;

    const SpawnResult earlier = spawnAt(w, 30, EntityKind::TestRocket, 2, events);

    REQUIRE(w.entityCount == 2);
    REQUIRE(w.entities[0].id == earlier.id.value); // owner 2 sorts before owner 6
    CHECK(w.entities[0].bounces == 0);
    CHECK(w.entities[0].flags == 0);
    REQUIRE(w.entities[1].id == later.id.value);
    CHECK(w.entities[1].bounces == 3);
    CHECK(w.entities[1].flags == 0xFF);
    CHECK(arrayIsCanonical(w));
}

TEST_CASE("a fifth rocket evicts the owner's oldest, and EntityEvicted comes before EntitySpawned")
{
    WorldState w = emptyWorld(kSeed);
    EventBuffer events;
    std::array<SpawnResult, 4> rockets;
    for (uint32_t i = 0; i < rockets.size(); ++i) {
        rockets[i] = spawnAt(w, 10 + i, EntityKind::TestRocket, 2, events);
        CHECK_FALSE(rockets[i].evicted.has_value());
    }
    // Other owners' entities, which no eviction of owner 2 may touch.
    spawnAt(w, 11, EntityKind::TestRocket, 1, events);
    spawnAt(w, 12, EntityKind::TestMine, 1, events);
    spawnAt(w, 12, EntityKind::TestTurret, 5, events);
    const WorldState before = w;
    events.clear();

    const SpawnResult fifth = spawnAt(w, 14, EntityKind::TestRocket, 2, events);

    REQUIRE(fifth.evicted.has_value());
    CHECK(*fifth.evicted == rockets[0].id);
    CHECK(findEntity(w, rockets[0].id) == nullptr);
    CHECK(findEntity(w, fifth.id) != nullptr);
    CHECK(countOwned(w, 2, EntityClass::Projectile) == 4);
    CHECK(w.entityCount == before.entityCount);
    CHECK(eventKinds(events) == std::vector<EventKind>{EventKind::EntityEvicted, EventKind::EntitySpawned});
    CHECK(events.items[0] == SimEvent{14, EventKind::EntityEvicted, 2, kNoSeat, 0, rockets[0].id.value});
    CHECK(events.items[1] == SimEvent{14, EventKind::EntitySpawned, 2, kNoSeat, 0, fifth.id.value});
    for (const EntityId survivor : {rockets[1].id, rockets[2].id, rockets[3].id}) {
        CHECK(findEntity(w, survivor) != nullptr);
    }
    for (const uint8_t other : {1, 5}) {
        for (const EntityClass cls : {EntityClass::Projectile, EntityClass::Trap, EntityClass::Deployable}) {
            CHECK(countOwned(w, other, cls) == countOwned(before, other, cls));
        }
    }
    CHECK(arrayIsCanonical(w));
}

TEST_CASE("another owner's entities are untouched by an eviction, byte for byte")
{
    WorldState w = emptyWorld(kSeed);
    EventBuffer events;
    for (uint32_t i = 0; i < 4; ++i) {
        spawnAt(w, 20 + i, EntityKind::TestRocket, 0, events);
        spawnAt(w, 20 + i, EntityKind::TestRocket, 7, events);
    }
    const WorldState before = w;

    spawnAt(w, 30, EntityKind::TestRocket, 0, events);

    std::size_t checked = 0;
    for (std::size_t i = 0; i < before.entityCount; ++i) {
        if (before.entities[i].ownerSeat == 7) {
            const EntityState* now = findEntity(w, EntityId{before.entities[i].id});
            REQUIRE(now != nullptr);
            CHECK(sameBytes(*now, before.entities[i]));
            ++checked;
        }
    }
    CHECK(checked == 4);
}

TEST_CASE("a fourth mine evicts the oldest mine, and a second turret evicts the first")
{
    WorldState w = emptyWorld(kSeed);
    EventBuffer events;
    std::array<SpawnResult, 3> mines;
    for (uint32_t i = 0; i < mines.size(); ++i) {
        mines[i] = spawnAt(w, 20 + i, EntityKind::TestMine, 4, events);
    }
    const SpawnResult turret = spawnAt(w, 25, EntityKind::TestTurret, 4, events);
    CHECK(countOwned(w, 4, EntityClass::Trap) == 3);
    CHECK(countOwned(w, 4, EntityClass::Deployable) == 1);

    const SpawnResult fourth = spawnAt(w, 30, EntityKind::TestMine, 4, events);
    REQUIRE(fourth.evicted.has_value());
    CHECK(*fourth.evicted == mines[0].id);
    CHECK(countOwned(w, 4, EntityClass::Trap) == 3);
    CHECK(findEntity(w, turret.id) != nullptr);

    const SpawnResult secondTurret = spawnAt(w, 31, EntityKind::TestTurret, 4, events);
    REQUIRE(secondTurret.evicted.has_value());
    CHECK(*secondTurret.evicted == turret.id);
    CHECK(countOwned(w, 4, EntityClass::Deployable) == 1);
    CHECK(findEntity(w, turret.id) == nullptr);
    CHECK(findEntity(w, secondTurret.id) != nullptr);
    // The mines were not the turret's concern, and the turret was not the mines'.
    CHECK(countOwned(w, 4, EntityClass::Trap) == 3);
    CHECK(arrayIsCanonical(w));
}

TEST_CASE("the caps are per class: a full set of one class never evicts another")
{
    WorldState w = emptyWorld(kSeed);
    EventBuffer events;
    for (uint32_t i = 0; i < 4; ++i) {
        CHECK_FALSE(spawnAt(w, 10 + i, EntityKind::TestRocket, 6, events).evicted.has_value());
    }
    for (uint32_t i = 0; i < 3; ++i) {
        CHECK_FALSE(spawnAt(w, 10 + i, EntityKind::TestMine, 6, events).evicted.has_value());
    }
    CHECK_FALSE(spawnAt(w, 10, EntityKind::TestTurret, 6, events).evicted.has_value());

    CHECK(w.entityCount == 8);
    CHECK(countOwned(w, 6, EntityClass::Projectile) == kMaxProjectilesPerOwner);
    CHECK(countOwned(w, 6, EntityClass::Trap) == kMaxTrapsPerOwner);
    CHECK(countOwned(w, 6, EntityClass::Deployable) == kMaxDeployablesPerOwner);
    // A Bouncer is a Projectile too: it shares the rockets' cap.
    const SpawnResult bouncer = spawnAt(w, 20, EntityKind::TestBouncer, 6, events);
    CHECK(bouncer.evicted.has_value());
    CHECK(countOwned(w, 6, EntityClass::Projectile) == kMaxProjectilesPerOwner);
}

TEST_CASE("the oldest is the smallest full spawnTick, not the smallest id: ids wrap at 65536 ticks")
{
    WorldState w = emptyWorld(kSeed);
    EventBuffer events;
    std::array<SpawnResult, 4> rockets;
    for (uint32_t i = 0; i < rockets.size(); ++i) {
        rockets[i] = spawnAt(w, 65534 + i, EntityKind::TestRocket, 0, events);
    }
    // The ids of ticks 65536 and 65537 carry tick bits 0 and 1, so they sort before the older two.
    CHECK(w.entities[0].id == rockets[2].id.value);
    CHECK(arrayIsCanonical(w));

    const SpawnResult fifth = spawnAt(w, 65538, EntityKind::TestRocket, 0, events);

    REQUIRE(fifth.evicted.has_value());
    CHECK(*fifth.evicted == rockets[0].id);
    CHECK(arrayIsCanonical(w));
    CHECK(w.entityCount == 4);
}

TEST_CASE("eight owners at every cap fill the array to 64, and a further spawn evicts its own owner's entity")
{
    WorldState w = emptyWorld(kSeed);
    EventBuffer events;
    for (uint8_t owner = 0; owner < kMaxKarts; ++owner) {
        for (uint32_t i = 0; i < 4; ++i) {
            CHECK_FALSE(spawnAt(w, 100 + i, EntityKind::TestRocket, owner, events).evicted.has_value());
        }
        for (uint32_t i = 0; i < 3; ++i) {
            CHECK_FALSE(spawnAt(w, 100 + i, EntityKind::TestMine, owner, events).evicted.has_value());
        }
        CHECK_FALSE(spawnAt(w, 100, EntityKind::TestTurret, owner, events).evicted.has_value());
    }
    REQUIRE(w.entityCount == 64);
    CHECK(arrayIsCanonical(w));
    const WorldState full = w;

    const SpawnResult extra = spawnAt(w, 200, EntityKind::TestRocket, 5, events);

    REQUIRE(extra.evicted.has_value());
    CHECK(ownerOf(*extra.evicted) == 5);
    CHECK(w.entityCount == 64);
    CHECK(arrayIsCanonical(w));
    for (std::size_t i = 0; i < full.entityCount; ++i) {
        if (full.entities[i].ownerSeat != 5) {
            const EntityState* kept = findEntity(w, EntityId{full.entities[i].id});
            REQUIRE(kept != nullptr);
            CHECK(sameBytes(*kept, full.entities[i]));
        }
    }
    for (uint8_t owner = 0; owner < kMaxKarts; ++owner) {
        CHECK(countOwned(w, owner, EntityClass::Projectile) == kMaxProjectilesPerOwner);
        CHECK(countOwned(w, owner, EntityClass::Trap) == kMaxTrapsPerOwner);
        CHECK(countOwned(w, owner, EntityClass::Deployable) == kMaxDeployablesPerOwner);
    }
}

TEST_CASE("five rockets by one owner in one tick get unique ids with slots 0 to 4, the last evicting the first")
{
    WorldState w = emptyWorld(kSeed);
    EventBuffer events;
    std::array<SpawnResult, 5> rockets;
    for (std::size_t i = 0; i < rockets.size(); ++i) {
        rockets[i] = spawnAt(w, 500, EntityKind::TestRocket, 6, events);
        CHECK(slotOf(rockets[i].id) == i);
        CHECK(ownerOf(rockets[i].id) == 6);
    }
    for (std::size_t i = 0; i < rockets.size(); ++i) {
        for (std::size_t j = i + 1; j < rockets.size(); ++j) {
            CHECK(rockets[i].id != rockets[j].id);
        }
    }
    REQUIRE(rockets[4].evicted.has_value());
    CHECK(*rockets[4].evicted == rockets[0].id);
    CHECK(w.entityCount == 4);
    CHECK(liveIds(w) ==
          std::vector<uint32_t>{rockets[1].id.value, rockets[2].id.value, rockets[3].id.value, rockets[4].id.value});
}

TEST_CASE("an id is not reused within a tick, even when the new entity evicts the only one that held it")
{
    WorldState w = emptyWorld(kSeed);
    EventBuffer events;

    const SpawnResult first = spawnAt(w, 7, EntityKind::TestTurret, 1, events);
    const SpawnResult second = spawnAt(w, 7, EntityKind::TestTurret, 1, events);

    REQUIRE(second.evicted.has_value());
    CHECK(*second.evicted == first.id);
    CHECK(second.id != first.id);
    CHECK(slotOf(second.id) == 1);
}

TEST_CASE("a slot byte that would wrap picks a slot no live entity of that owner and tick holds")
{
    WorldState w = emptyWorld(kSeed);
    EventBuffer events;

    for (uint32_t i = 0; i < 300; ++i) {
        const SpawnResult r = spawnAt(w, 5, EntityKind::TestRocket, 0, events);
        if (i < 256) {
            CHECK(slotOf(r.id) == i);
        }
        REQUIRE(findEntity(w, r.id) != nullptr);
        REQUIRE(arrayIsCanonical(w));
        REQUIRE(w.entityCount == std::min<uint32_t>(i + 1, kMaxProjectilesPerOwner));
    }
    // The fallback must also avoid slots that no eviction is about to free: mines have a cap of their own.
    for (uint32_t i = 0; i < 3; ++i) {
        const SpawnResult mine = spawnAt(w, 5, EntityKind::TestMine, 0, events);
        CHECK_FALSE(mine.evicted.has_value());
        REQUIRE(findEntity(w, mine.id) != nullptr);
        REQUIRE(arrayIsCanonical(w));
        REQUIRE(w.entityCount == 5 + i);
    }
}

TEST_CASE("ids are replay-stable: skipping one seat's spawn changes no other id (ADR-004)")
{
    WorldState a = emptyWorld(kSeed);
    WorldState b = emptyWorld(kSeed);
    EventBuffer events;

    const SpawnResult a1 = spawnAt(a, 10, EntityKind::TestRocket, 1, events);
    const SpawnResult a2 = spawnAt(a, 10, EntityKind::TestRocket, 2, events);
    const SpawnResult a3 = spawnAt(a, 11, EntityKind::TestRocket, 1, events);
    const SpawnResult b2 = spawnAt(b, 10, EntityKind::TestRocket, 2, events);
    const SpawnResult b3 = spawnAt(b, 11, EntityKind::TestRocket, 1, events);

    CHECK(a1.id == makeEntityId(1, 10, 0));
    CHECK(a2.id == b2.id);
    CHECK(a3.id == b3.id);

    // And with the first one gone again, A is byte for byte the world that never had it.
    despawnEntity(a, a1.id, events);
    CHECK(sameBytes(a, b));
}

TEST_CASE("findEntity finds every live id and returns nullptr for the others")
{
    WorldState w = emptyWorld(kSeed);
    EventBuffer events;
    CHECK(findEntity(w, EntityId{0}) == nullptr); // an empty world: id 0 is not a live entity

    std::vector<SpawnResult> spawned;
    for (const uint8_t owner : {3, 1, 6, 4}) {
        spawned.push_back(spawnAt(w, 40, EntityKind::TestRocket, owner, events));
        spawned.push_back(spawnAt(w, 45, EntityKind::TestMine, owner, events));
    }

    for (const SpawnResult& s : spawned) {
        EntityState* found = findEntity(w, s.id);
        REQUIRE(found != nullptr);
        CHECK(found->id == s.id.value);
    }
    // Absent: before the first id, between two, after the last, and an id that only the empty tail would match.
    CHECK(findEntity(w, makeEntityId(0, 0, 0)) == nullptr);
    CHECK(findEntity(w, makeEntityId(3, 41, 0)) == nullptr);
    CHECK(findEntity(w, makeEntityId(3, 40, 1)) == nullptr);
    CHECK(findEntity(w, makeEntityId(7, 0xFFFF, 0xFF)) == nullptr);
    CHECK(findEntity(w, EntityId{0}) == nullptr);

    // The const overload finds the very same slot.
    const WorldState& readOnly = w;
    for (const SpawnResult& s : spawned) {
        CHECK(findEntity(readOnly, s.id) == findEntity(w, s.id));
    }
    CHECK(findEntity(readOnly, makeEntityId(3, 41, 0)) == nullptr);

    despawnEntity(w, spawned[2].id, events);
    CHECK(findEntity(w, spawned[2].id) == nullptr);
    CHECK(findEntity(w, spawned[3].id) != nullptr);
}

TEST_CASE("an entity may have id 0 (seat 0, tick 0, slot 0) and still be found")
{
    WorldState w = emptyWorld(kSeed);
    EventBuffer events;
    const SpawnResult r = spawnAt(w, 0, EntityKind::TestRocket, 0, events);

    CHECK(r.id.value == 0);
    CHECK(findEntity(w, r.id) == &w.entities[0]);
    despawnEntity(w, r.id, events);
    CHECK(findEntity(w, r.id) == nullptr);
}

TEST_CASE("despawnEntity emits one event of the kind it is given, and ignores an id that is not live")
{
    WorldState w = emptyWorld(kSeed);
    EventBuffer events;
    const SpawnResult a = spawnAt(w, 12, EntityKind::TestRocket, 2, events);
    const SpawnResult b = spawnAt(w, 13, EntityKind::TestRocket, 2, events);
    const SpawnResult c = spawnAt(w, 14, EntityKind::TestMine, 2, events);
    events.clear();
    w.tick = 20;

    despawnEntity(w, b.id, events); // from the middle of the array
    REQUIRE(events.count == 1);
    CHECK(events.items[0] == SimEvent{20, EventKind::EntityDespawned, 2, kNoSeat, 0, b.id.value});
    CHECK(liveIds(w) == std::vector<uint32_t>{a.id.value, c.id.value});
    CHECK(arrayIsCanonical(w));

    despawnEntity(w, a.id, events, EventKind::EntityHitKart);
    REQUIRE(events.count == 2);
    CHECK(events.items[1].kind == EventKind::EntityHitKart);
    CHECK(events.items[1].entity == a.id.value);

    const WorldState before = w;
    despawnEntity(w, b.id, events); // already gone
    despawnEntity(w, makeEntityId(0, 0, 0), events);
    CHECK(events.count == 2);
    CHECK(sameBytes(w, before));

    despawnEntity(w, c.id, events);
    CHECK(w.entityCount == 0);
    w.tick = 0;
    CHECK(sameBytes(w, emptyWorld(kSeed))); // nothing but zeros is left behind
}

TEST_CASE("a request that names no kind or no seat spawns nothing, changes nothing and emits nothing")
{
    WorldState w = emptyWorld(kSeed);
    EventBuffer events;
    spawnAt(w, 3, EntityKind::TestRocket, 0, events);
    const WorldState before = w;
    events.clear();

    // M6: 10 is a kind nobody has: 5-6 are the Rocket and the Mine (M3), 7-9 Shell, FrostShot, Sentry (M6 Task 1).
    for (const EntityKind kind : {EntityKind::None, static_cast<EntityKind>(10), static_cast<EntityKind>(255)}) {
        const SpawnResult r = spawnEntity(w, request(kind, 0), events);
        CHECK(r.id == EntityId{});
        CHECK_FALSE(r.evicted.has_value());
    }
    for (const uint8_t seat : {kMaxKarts, 9, 255}) {
        const SpawnResult r = spawnEntity(w, request(EntityKind::TestRocket, seat), events);
        CHECK(r.id == EntityId{});
        CHECK_FALSE(r.evicted.has_value());
    }
    CHECK(events.count == 0);
    CHECK(sameBytes(w, before));
}

TEST_CASE("a full array that breaks the caps, as a decoded snapshot can, refuses a spawn instead of writing past it")
{
    // The snapshot decoder's validWorld does not check the per-owner caps, so a client can hold a world in which one
    // seat owns every slot. A spawn for another seat then finds no victim and a full array.
    WorldState w = emptyWorld(kSeed);
    w.tick = 1000;
    for (uint32_t i = 0; i < kMaxEntities; ++i) {
        EntityState& e = w.entities[i];
        e.kind = EntityKind::TestRocket;
        e.ownerSeat = 0;
        e.spawnTick = 900;
        e.ticksLeft = 100;
        e.id = makeEntityId(0, 900, static_cast<uint8_t>(i)).value;
    }
    w.entityCount = kMaxEntities;
    const WorldState before = w;
    EventBuffer events;

    const SpawnResult r = spawnEntity(w, request(EntityKind::TestRocket, 1), events);

    CHECK(r.id == EntityId{});
    CHECK_FALSE(r.evicted.has_value());
    CHECK(w.entityCount == kMaxEntities);
    CHECK(events.count == 0);
    CHECK(sameBytes(w, before)); // the guard's mutant makes entityCount 65 and writes past entities[63]
}

TEST_CASE("countOwned counts one seat's live entities of one class")
{
    WorldState w = emptyWorld(kSeed);
    EventBuffer events;
    CHECK(countOwned(w, 0, EntityClass::Projectile) == 0);

    spawnAt(w, 1, EntityKind::TestRocket, 0, events);
    spawnAt(w, 2, EntityKind::TestBouncer, 0, events);
    spawnAt(w, 3, EntityKind::TestMine, 0, events);
    spawnAt(w, 4, EntityKind::TestRocket, 1, events);

    CHECK(countOwned(w, 0, EntityClass::Projectile) == 2);
    CHECK(countOwned(w, 0, EntityClass::Trap) == 1);
    CHECK(countOwned(w, 0, EntityClass::Deployable) == 0);
    CHECK(countOwned(w, 1, EntityClass::Projectile) == 1);
    CHECK(countOwned(w, 7, EntityClass::Projectile) == 0);
}
} // TEST_SUITE("sim/entities")
