// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Pocket Mines (M3 Task 3; spec §3, D7): dropMine spawns a mine behind the kart, and stepEntities lets it fall, rest
// where it first touches the arena and go off under the first kart other than its owner's that touches it. The phases
// are called directly, as M1's EntityPhaseTest does: a floor with its top at y = 0, and here and there a ledge.
#include "core/FpEnv.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/Phases.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchPhases.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/EntityState.hpp"
#include "sim/world/EntityStore.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"
#include "support/MathTestSupport.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>

using namespace kr::sim;
using kr::core::ScopedSimFpState;
using kr::core::Vec3;
using kr::test::KartInputs;
using kr::test::nearlyEqual;
using kr::test::provingGroundsWorld;

namespace {

// The floor, and a ledge 3 m high over z in [0, 10].
ArenaDef ledgeArena()
{
    ArenaDef arena;
    arena.name = "mines ledge";
    arena.parts.emplace_back(BoxPart{{0.0f, -1.0f, 0.0f}, {50.0f, 1.0f, 50.0f}});
    arena.parts.emplace_back(BoxPart{{0.0f, 1.5f, 5.0f}, {5.0f, 1.5f, 5.0f}});
    return arena;
}

struct Rig {
    ScopedSimFpState fpState;
    HandlingDef h;
    PhysicsWorld world{ledgeArena(), HandlingDef{}};
    WorldState w = emptyWorld(0x4B52);
    std::array<KartScratch, kMaxKarts> scratch{};
    EventBuffer events;
    StepDiagnostics diag;
    DamageList damage;

    void kart(std::size_t seat, Vec3 position, float yawRad = 0.0f)
    {
        placeKart(w.karts[seat], h, position, yawRad, 0.0f);
        scratch[seat].startPosition = position;
    }

    // The kart sweeps from where it is by `by` within this tick.
    void moveKart(std::size_t seat, Vec3 by)
    {
        scratch[seat].startPosition = w.karts[seat].position;
        w.karts[seat].position += by;
    }

    void restKarts()
    {
        for (std::size_t seat = 0; seat < kMaxKarts; ++seat) {
            scratch[seat].startPosition = w.karts[seat].position;
        }
    }

    // A mine already resting on the floor at (x, 0.4, z), spawned at the world's tick; its spawn event is cleared.
    EntityId resting(uint8_t owner, float x, float z)
    {
        SpawnRequest r;
        r.kind = EntityKind::Mine;
        r.ownerSeat = owner;
        r.position = Vec3{x, 0.4f, z};
        const EntityId id = spawnEntity(w, r, events).id;
        findEntity(w, id)->flags = kEntityResting;
        events.clear();
        return id;
    }

    // The newest entity of the seat, which dropMine has just made.
    EntityId drop(uint8_t seat)
    {
        dropMine(w, seat, events);
        bool found = false;
        EntityId newest{0}; // seat 0's first spawn at tick 0 really is id 0
        for (std::size_t i = 0; i < w.entityCount; ++i) {
            if (w.entities[i].ownerSeat == seat && w.entities[i].spawnTick == w.tick) {
                newest = EntityId{std::max(newest.value, w.entities[i].id)};
                found = true;
            }
        }
        REQUIRE(found);
        return newest;
    }

    void step(bool withDamage = true)
    {
        stepEntities(world, h, w, scratch, events, diag, withDamage ? &damage : nullptr);
        ++w.tick;
    }

    [[nodiscard]] const EntityState* find(EntityId id) const { return findEntity(w, id); }

    [[nodiscard]] int count(EventKind kind) const
    {
        return static_cast<int>(
            std::ranges::count_if(events.view(), [kind](const SimEvent& e) { return e.kind == kind; }));
    }
};

} // namespace

TEST_SUITE("sim/mines") {
TEST_CASE("dropMine spawns one mine 1.6 m behind the kart, still and not resting, and spends nothing")
{
    Rig rig;
    rig.w.tick = 77;
    rig.kart(3, {4.0f, 0.6f, -2.0f}, 0.5f);
    KartState& k = rig.w.karts[3];
    k.weapon = static_cast<uint8_t>(WeaponKind::PocketMines);
    k.ammo = 1;
    k.weaponCooldown = 15;
    k.velocity = Vec3{3.0f, 0.0f, 9.0f};

    rig.drop(3);

    REQUIRE(rig.w.entityCount == 1);
    const EntityState& e = rig.w.entities[0];
    CHECK(e.kind == EntityKind::Mine);
    CHECK(int{e.ownerSeat} == 3);
    CHECK(e.id == makeEntityId(3, 77, 0).value);
    const Vec3 forward = kr::core::rotate(k.orientation, Vec3{0.0f, 0.0f, 1.0f});
    CHECK(nearlyEqual(e.position, k.position - forward * 1.6f, 1e-5f));
    CHECK(e.velocity == Vec3{});
    CHECK(e.flags == 0);
    CHECK(int{e.ticksLeft} == 1800);
    CHECK(rig.count(EventKind::EntitySpawned) == 1);
    CHECK(int{k.weapon} == static_cast<int>(WeaponKind::PocketMines));
    CHECK(int{k.ammo} == 1);
    CHECK(int{k.weaponCooldown} == 15);
}

TEST_CASE("a mine dropped off a ledge falls and rests on the floor below, with damage set or null")
{
    for (const bool withDamage : {true, false}) {
        CAPTURE(withDamage);
        Rig rig;
        rig.kart(0, {0.0f, 3.6f, 0.5f}); // facing +z on the ledge, its tail over the edge at z = 0
        const EntityId id = rig.drop(0);
        rig.step(withDamage);
        REQUIRE(rig.find(id) != nullptr);
        CHECK(rig.find(id)->flags == 0);
        CHECK(rig.find(id)->position.y < 3.6f); // falling
        for (int i = 0; i < 89; ++i) {
            rig.step(withDamage);
        }
        const EntityState* e = rig.find(id);
        REQUIRE(e != nullptr);
        CHECK(e->flags == kEntityResting);
        CHECK(e->velocity == Vec3{});
        CHECK(nearlyEqual(e->position.y, 0.4f, 0.01f)); // its 0.4 m radius on the floor
        CHECK(e->position.x == 0.0f);
        CHECK(nearlyEqual(e->position.z, -1.1f, 1e-6f));
        CHECK(rig.damage.count == 0);
    }
}

TEST_CASE("a resting mine's state does not change from tick to tick, apart from ticksLeft")
{
    Rig rig;
    rig.kart(0, {0.0f, 0.6f, -10.0f});
    const EntityId id = rig.drop(0);
    for (int i = 0; i < 30; ++i) {
        rig.step();
    }
    REQUIRE(rig.find(id) != nullptr);
    REQUIRE(rig.find(id)->flags == kEntityResting);
    EntityState before = *rig.find(id);
    for (int i = 0; i < 100; ++i) {
        rig.step();
        const EntityState* now = rig.find(id);
        REQUIRE(now != nullptr);
        CHECK(int{now->ticksLeft} == int{before.ticksLeft} - 1);
        before.ticksLeft = now->ticksLeft;
        CHECK(std::memcmp(now, &before, sizeof before) == 0);
    }
}

TEST_CASE("the owner drives through its own mine untouched")
{
    Rig rig;
    const EntityId id = rig.resting(2, 0.0f, 0.0f);
    const EntityState before = *rig.find(id);
    rig.kart(2, {0.0f, 0.6f, -3.0f});
    rig.restKarts();
    rig.moveKart(2, {0.0f, 0.0f, 6.0f}); // straight across it
    rig.step();
    REQUIRE(rig.find(id) != nullptr);
    CHECK(rig.find(id)->position == before.position);
    CHECK(rig.events.count == 0);
    CHECK(rig.damage.count == 0);
}

TEST_CASE("another kart that touches a mine gets one entry of 100 and the mine despawns")
{
    Rig rig;
    rig.w.tick = 12;
    const EntityId id = rig.resting(2, 0.0f, 0.0f);
    rig.kart(2, {5.0f, 0.6f, 0.0f}); // the owner, near but not touching
    rig.kart(6, {0.0f, 0.6f, -3.0f});
    rig.restKarts();
    rig.moveKart(6, {0.0f, 0.0f, 6.0f});
    rig.step();
    CHECK(rig.find(id) == nullptr);
    REQUIRE(rig.damage.count == 1);
    const DamageEntry& d = rig.damage.items[0];
    CHECK(int{d.victim} == 6);
    CHECK(int{d.attacker} == 2);
    CHECK(int{d.amount} == 100);
    CHECK(d.cause == DamageCause::Mine);
    CHECK_FALSE(d.lethal);
    CHECK(rig.events.count == 2);
    CHECK(rig.events.view()[0] == SimEvent{12, EventKind::EntityHitKart, 6, kNoSeat, 0, id.value});
    CHECK(rig.events.view()[1] == SimEvent{12, EventKind::EntityDespawned, 2, kNoSeat, 0, id.value});
}

TEST_CASE("with damage null, a kart still sets a mine off, and nothing is pushed")
{
    Rig rig;
    const EntityId id = rig.resting(2, 0.0f, 0.0f);
    rig.kart(6, {0.0f, 0.6f, -3.0f});
    rig.restKarts();
    rig.moveKart(6, {0.0f, 0.0f, 6.0f});
    rig.step(false);
    CHECK(rig.find(id) == nullptr);
    CHECK(rig.count(EventKind::EntityHitKart) == 1);
    CHECK(rig.damage.count == 0);
}

TEST_CASE("at 1,800 ticks a mine despawns quietly")
{
    Rig rig;
    rig.kart(0, {0.0f, 0.6f, -10.0f});
    const EntityId id = rig.drop(0);
    for (int i = 0; i < 1799; ++i) {
        rig.step();
    }
    REQUIRE(rig.find(id) != nullptr);
    rig.events.clear();
    rig.step();
    CHECK(rig.find(id) == nullptr);
    CHECK(rig.events.count == 1);
    CHECK(rig.count(EventKind::EntityDespawned) == 1);
    CHECK(rig.damage.count == 0);
}

TEST_CASE("a fourth mine evicts the owner's oldest")
{
    Rig rig;
    rig.kart(5, {0.0f, 0.6f, -10.0f});
    std::array<EntityId, 4> ids{};
    for (std::size_t i = 0; i < ids.size(); ++i) {
        rig.w.tick = static_cast<Tick>(15 * i);
        ids[i] = rig.drop(5);
    }
    CHECK(countOwned(rig.w, 5, EntityClass::Trap) == 3);
    CHECK(rig.find(ids[0]) == nullptr);
    for (std::size_t i = 1; i < ids.size(); ++i) {
        CHECK(rig.find(ids[i]) != nullptr);
    }
    REQUIRE(rig.count(EventKind::EntityEvicted) == 1);
    const auto evicted =
        std::ranges::find_if(rig.events.view(), [](const SimEvent& e) { return e.kind == EventKind::EntityEvicted; });
    CHECK(evicted->entity == ids[0].value);
}

TEST_CASE("a mine dropped with the tail against a wall rests on the kart's side of it (review I1)")
{
    for (const float face : {proving::kWallFaceZ, proving::kMeshWallFaceZ}) { // the 1 m box, the one-sided mesh
        CAPTURE(face);
        MatchRules rules;
        rules.combat = true;
        Simulation sim(provingGroundsWorld(), HandlingDef{}, 1, rules);
        WorldState& w = sim.state();
        const HandlingDef& h = sim.handling();
        // Facing +z, the capsule's back (1.0 m behind the centre) 1 mm from the face: the drop point, 1.6 m behind the
        // centre, is past it.
        placeKart(w.karts[0], h, {60.0f, rideHeight(h), face + 1.001f}, 0.0f, 0.0f);
        w.karts[0].weapon = static_cast<uint8_t>(WeaponKind::PocketMines);
        w.karts[0].ammo = 3;
        EventBuffer events;
        for (int t = 0; t < 120; ++t) {
            KartInputs inputs{};
            inputs[0].buttons = t == 0 ? static_cast<uint8_t>(kFireHeld | kFirePressed) : uint8_t{0};
            events.clear();
            sim.step(inputs, events);
        }
        REQUIRE(w.entityCount == 1);
        const EntityState& mine = w.entities[0];
        CHECK(mine.flags == kEntityResting);
        CHECK(mine.position.z >= face + 0.4f);            // its 0.4 m radius clear of the face, on the kart's side
        CHECK(nearlyEqual(mine.position.y, 0.4f, 0.01f)); // on the floor
    }
}
} // TEST_SUITE("sim/mines")
