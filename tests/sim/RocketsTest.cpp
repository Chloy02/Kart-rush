// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tri-Rockets (M3 Task 3; spec §3, D6, D7): fireRocket spawns an arming rocket on the muzzle, and stepEntities rides
// it there for the wind-up, launches it, flies it and turns its hits into DamageEntry values. The phases are called
// directly, on a flat floor with its top at y = 0, as M1's EntityPhaseTest does.
#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"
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
#include <doctest/doctest.h>

using namespace kr::sim;
using kr::core::ScopedSimFpState;
using kr::core::Vec3;
using kr::test::KartInputs;
using kr::test::nearlyEqual;
using kr::test::provingGroundsWorld;

namespace {

ArenaDef floorArena()
{
    ArenaDef arena;
    arena.name = "rockets floor";
    arena.parts.emplace_back(BoxPart{{0.0f, -1.0f, 0.0f}, {50.0f, 1.0f, 50.0f}});
    return arena;
}

// One call of the entity phase and what it reads and writes. The floating-point state is pinned first.
struct Rig {
    ScopedSimFpState fpState;
    HandlingDef h;
    PhysicsWorld world{floorArena(), HandlingDef{}};
    WorldState w = emptyWorld(0x4B52);
    std::array<KartScratch, kMaxKarts> scratch{};
    EventBuffer events;
    StepDiagnostics diag;
    DamageList damage;

    void kart(std::size_t seat, Vec3 position, float yawRad = 0.0f, float speed = 0.0f)
    {
        placeKart(w.karts[seat], h, position, yawRad, speed);
        scratch[seat].startPosition = position;
    }

    // Every kart moves by its own velocity this tick, as the drive would have moved it.
    void driveKarts()
    {
        for (std::size_t seat = 0; seat < kMaxKarts; ++seat) {
            scratch[seat].startPosition = w.karts[seat].position;
            w.karts[seat].position += w.karts[seat].velocity * kDt;
        }
    }

    // A rocket already in flight (no arming flag), spawned at the world's tick; its spawn event is cleared.
    EntityId flying(uint8_t owner, Vec3 position, Vec3 velocity)
    {
        SpawnRequest r;
        r.kind = EntityKind::Rocket;
        r.ownerSeat = owner;
        r.position = position;
        r.velocity = velocity;
        const EntityId id = spawnEntity(w, r, events).id;
        events.clear();
        return id;
    }

    // The press tick's spawn; returns the new rocket's id.
    EntityId fire(uint8_t seat)
    {
        fireRocket(w, seat, events);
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

    [[nodiscard]] Vec3 forward(std::size_t seat) const
    {
        return kr::core::rotate(w.karts[seat].orientation, Vec3{0.0f, 0.0f, 1.0f});
    }
};

void checkEntry(const DamageEntry& e, int victim, int attacker, int amount)
{
    CHECK(int{e.victim} == victim);
    CHECK(int{e.attacker} == attacker);
    CHECK(int{e.amount} == amount);
    CHECK(e.cause == DamageCause::Rocket);
    CHECK_FALSE(e.lethal);
}

} // namespace

TEST_SUITE("sim/rockets") {
TEST_CASE("fireRocket spawns one arming rocket on the muzzle with the wind-up in aux, and spends nothing")
{
    Rig rig;
    rig.w.tick = 40;
    rig.kart(2, {3.0f, 0.6f, -4.0f}, 0.5f, 12.0f);
    KartState& k = rig.w.karts[2];
    k.weapon = static_cast<uint8_t>(WeaponKind::TriRockets);
    k.ammo = 2;
    k.weaponCooldown = 15;
    const KartState before = k;

    fireRocket(rig.w, 2, rig.events);

    REQUIRE(rig.w.entityCount == 1);
    const EntityState& e = rig.w.entities[0];
    CHECK(e.kind == EntityKind::Rocket);
    CHECK(int{e.ownerSeat} == 2);
    CHECK(e.id == makeEntityId(2, 40, 0).value);
    CHECK(e.flags == kEntityArming);
    CHECK(int{e.aux} == 6);
    CHECK(int{e.ticksLeft} == 186);
    CHECK(e.position == muzzle(k));
    CHECK(rig.count(EventKind::EntitySpawned) == 1);
    // The bookkeeping is fireWeapons' (I2).
    CHECK(k.weapon == before.weapon);
    CHECK(k.ammo == before.ammo);
    CHECK(k.weaponCooldown == before.weaponCooldown);
}

TEST_CASE("the rocket rides the muzzle for 6 ticks, then flies at 35 m/s plus the kart's velocity")
{
    Rig rig;
    rig.kart(2, {0.0f, 0.6f, 0.0f}, 0.5f, 12.0f);
    const EntityId id = rig.fire(2);
    for (int i = 0; i < 6; ++i) {
        CAPTURE(i);
        rig.driveKarts();
        rig.step();
        const EntityState* e = rig.find(id);
        REQUIRE(e != nullptr);
        CHECK(nearlyEqual(e->position, muzzle(rig.w.karts[2]), 1e-5f));
        CHECK(e->flags == kEntityArming);
        CHECK(int{e->aux} == 5 - i);
    }
    rig.driveKarts();
    rig.step();
    const EntityState* e = rig.find(id);
    REQUIRE(e != nullptr);
    const Vec3 launch = rig.forward(2) * 35.0f + rig.w.karts[2].velocity;
    CHECK(e->flags == 0);
    CHECK(nearlyEqual(e->velocity, launch, 1e-4f));
    CHECK(nearlyEqual(e->position, muzzle(rig.w.karts[2]) + launch * kDt, 1e-4f));
    CHECK(int{e->ticksLeft} == 186 - 7);
    CHECK(rig.damage.count == 0);
}

TEST_CASE("an arming rocket is not swept: a kart on the muzzle is hit only on the launch tick")
{
    Rig rig;
    rig.kart(0, {0.0f, 0.6f, 0.0f});
    rig.kart(6, {0.0f, 0.6f, 2.2f}); // its capsule covers the muzzle at z = 1.5
    const EntityId id = rig.fire(0);
    rig.events.clear();
    for (int i = 0; i < 6; ++i) {
        rig.step();
    }
    CHECK(rig.find(id) != nullptr);
    CHECK(rig.count(EventKind::EntityHitKart) == 0);
    CHECK(rig.damage.count == 0);
    rig.step();
    CHECK(rig.find(id) == nullptr);
    CHECK(rig.count(EventKind::EntityHitKart) == 1);
    REQUIRE(rig.damage.count == 1);
    checkEntry(rig.damage.items[0], 6, 0, 45);
}

TEST_CASE("a kart dead ahead gets exactly one entry, of 45, and a kart 2 m from the blast one of 20")
{
    Rig rig;
    rig.w.tick = 9;
    rig.kart(0, {-20.0f, 0.6f, 0.0f});
    rig.kart(3, {0.0f, 0.6f, 10.0f});   // the capsule's front at z = 9.0: the rocket's centre meets it at z = 8.75
    rig.kart(5, {2.45f, 0.6f, 8.75f});  // chassis surface 2.0 m from the blast
    rig.kart(6, {-3.45f, 0.6f, 8.75f}); // 3.0 m: outside the 2.5 m
    const EntityId id = rig.flying(0, {0.0f, 0.6f, 8.0f}, {0.0f, 0.0f, 60.0f});
    rig.step();
    CHECK(rig.find(id) == nullptr);
    REQUIRE(rig.damage.count == 2);
    checkEntry(rig.damage.items[0], 3, 0, 45);
    checkEntry(rig.damage.items[1], 5, 0, 20);
    // The events are M1's: the hit (seatA the victim) and the despawn.
    CHECK(rig.events.count == 2);
    CHECK(rig.events.view()[0] == SimEvent{9, EventKind::EntityHitKart, 3, kNoSeat, 0, id.value});
    CHECK(rig.events.view()[1] == SimEvent{9, EventKind::EntityDespawned, 0, kNoSeat, 0, id.value});
}

TEST_CASE("an arena hit gives splash only, and only within 2.5 m of the chassis surface")
{
    Rig rig;
    rig.kart(0, {-20.0f, 0.6f, 0.0f});
    rig.kart(1, {3.0f, 0.6f, 0.0f}); // surface about 1.6 m from the blast at (1, 0.25, 0)
    rig.kart(2, {5.0f, 0.6f, 0.0f}); // about 3.6 m
    const EntityId id = rig.flying(0, {1.0f, 1.0f, 0.0f}, {0.0f, -60.0f, 0.0f});
    rig.step();
    CHECK(rig.find(id) == nullptr);
    CHECK(rig.count(EventKind::EntityHitKart) == 0);
    CHECK(rig.count(EventKind::EntityDespawned) == 1);
    REQUIRE(rig.damage.count == 1);
    checkEntry(rig.damage.items[0], 1, 0, 20);
}

TEST_CASE("the owner takes nothing from its own rockets, even point blank")
{
    Rig rig;
    rig.kart(4, {0.0f, 0.6f, 0.0f});
    SUBCASE("a rocket that starts inside its owner flies through it")
    {
        const EntityId id = rig.flying(4, {0.0f, 0.6f, -0.5f}, {0.0f, 0.0f, 60.0f});
        rig.step();
        rig.step();
        CHECK(rig.find(id) != nullptr);
        CHECK(rig.events.count == 0);
    }
    SUBCASE("a blast on the floor beside its owner splashes nobody")
    {
        const EntityId id = rig.flying(4, {1.0f, 1.0f, 0.0f}, {0.0f, -60.0f, 0.0f});
        rig.step();
        CHECK(rig.find(id) == nullptr);
    }
    SUBCASE("a fired rocket launches from the muzzle without touching its owner")
    {
        const EntityId id = rig.fire(4);
        for (int i = 0; i < 10; ++i) {
            rig.step();
        }
        CHECK(rig.find(id) != nullptr);
        CHECK(rig.count(EventKind::EntityHitKart) == 0);
    }
    CHECK(rig.damage.count == 0);
}

TEST_CASE("with damage null, a rocket still arms, launches, flies and hits, pushing nothing")
{
    Rig rig;
    rig.kart(0, {0.0f, 0.6f, 0.0f});
    rig.kart(1, {0.0f, 0.6f, 6.0f});
    const EntityId id = rig.fire(0);
    for (int i = 0; i < 6; ++i) {
        rig.step(false);
        REQUIRE(rig.find(id) != nullptr);
        CHECK(rig.find(id)->flags == kEntityArming);
    }
    rig.step(false);
    REQUIRE(rig.find(id) != nullptr);
    CHECK(rig.find(id)->flags == 0);
    CHECK(nearlyEqual(rig.find(id)->position, muzzle(rig.w.karts[0]) + rig.forward(0) * (35.0f * kDt), 1e-4f));
    rig.events.clear();
    for (int i = 0; i < 10 && rig.find(id) != nullptr; ++i) {
        rig.step(false);
    }
    CHECK(rig.find(id) == nullptr);
    CHECK(rig.count(EventKind::EntityHitKart) == 1);
    CHECK(rig.damage.count == 0);
}

TEST_CASE("at 186 ticks a rocket fizzles quietly: a despawn, no entry, no splash")
{
    Rig rig;
    rig.kart(0, {0.0f, 50.6f, 0.0f}); // high above the floor: nothing to hit
    // Beside where it ends (the muzzle at z = 1.5 plus 180 ticks at 35 m/s, z = 106.5), clear of its path.
    rig.kart(3, {2.0f, 50.6f, 106.5f});
    const EntityId id = rig.fire(0);
    for (int i = 0; i < 185; ++i) {
        rig.step();
    }
    REQUIRE(rig.find(id) != nullptr);
    CHECK(int{rig.find(id)->ticksLeft} == 1);
    rig.events.clear();
    rig.step();
    CHECK(rig.find(id) == nullptr);
    CHECK(rig.events.count == 1);
    CHECK(rig.count(EventKind::EntityDespawned) == 1);
    CHECK(rig.damage.count == 0);
}

TEST_CASE("the 4-projectile cap evicts the owner's oldest rocket")
{
    Rig rig;
    rig.kart(1, {0.0f, 0.6f, 0.0f});
    std::array<EntityId, 5> ids{};
    for (std::size_t i = 0; i < ids.size(); ++i) {
        rig.w.tick = static_cast<Tick>(15 * i);
        ids[i] = rig.fire(1);
    }
    CHECK(countOwned(rig.w, 1, EntityClass::Projectile) == 4);
    CHECK(rig.find(ids[0]) == nullptr);
    for (std::size_t i = 1; i < ids.size(); ++i) {
        CHECK(rig.find(ids[i]) != nullptr);
    }
    REQUIRE(rig.count(EventKind::EntityEvicted) == 1);
    const auto evicted =
        std::ranges::find_if(rig.events.view(), [](const SimEvent& e) { return e.kind == EventKind::EntityEvicted; });
    CHECK(evicted->entity == ids[0].value);
}

TEST_CASE("an arming rocket whose owner is wrecked still launches, along the wreck's forward")
{
    Rig rig;
    rig.kart(0, {0.0f, 0.6f, 0.0f}, 0.0f, 10.0f);
    const EntityId id = rig.fire(0);
    rig.step();
    rig.step();
    KartState& owner = rig.w.karts[0];
    owner.life = LifeState::Wrecked; // as applyDamage leaves a wreck: still, where it was
    owner.velocity = Vec3{};
    for (int i = 0; i < 4; ++i) {
        rig.step();
    }
    REQUIRE(rig.find(id) != nullptr);
    CHECK(rig.find(id)->flags == kEntityArming);
    rig.step();
    const EntityState* e = rig.find(id);
    REQUIRE(e != nullptr);
    CHECK(e->flags == 0);
    CHECK(nearlyEqual(e->velocity, rig.forward(0) * 35.0f, 1e-4f));
}

TEST_CASE("a rocket fired with the nose against a wall blasts on the owner's side of it, splash only (review I1)")
{
    for (const float face : {proving::kWallFaceZ, proving::kMeshWallFaceZ}) { // the 1 m box, the one-sided mesh
        CAPTURE(face);
        MatchRules rules;
        rules.combat = true;
        Simulation sim(provingGroundsWorld(), HandlingDef{}, 1, rules);
        WorldState& w = sim.state();
        const HandlingDef& h = sim.handling();
        // Seat 0 faces -z, the capsule's front (1.0 m ahead of the centre) 1 mm from the face: the muzzle is past it.
        placeKart(w.karts[0], h, {60.0f, rideHeight(h), face + 1.001f}, kr::core::kPi, 0.0f);
        placeKart(w.karts[1], h, {60.0f, rideHeight(h), face - 12.0f}, 0.0f, 0.0f); // 12 m behind, dead ahead
        // Beside the shooter, its chassis surface about 2.1 m from a blast at the face: within the splash.
        placeKart(w.karts[2], h, {62.5f, rideHeight(h), face + 1.001f}, kr::core::kPi, 0.0f);
        REQUIRE(muzzle(w.karts[0]).z < face);
        w.karts[0].weapon = static_cast<uint8_t>(WeaponKind::TriRockets);
        w.karts[0].ammo = 3;
        EventBuffer events;
        int hits = 0;
        for (int t = 0; t < 30; ++t) {
            KartInputs inputs{};
            inputs[0].buttons = t == 0 ? static_cast<uint8_t>(kFireHeld | kFirePressed) : uint8_t{0};
            events.clear();
            sim.step(inputs, events);
            hits += static_cast<int>(std::ranges::count_if(
                events.view(), [](const SimEvent& e) { return e.kind == EventKind::EntityHitKart; }));
            if (t == 6) { // the launch tick: it blasts there and then
                CHECK(w.entityCount == 0);
            }
        }
        CHECK(hits == 0);
        CHECK(int{w.karts[1].health} == 100);
        CHECK(int{w.karts[1].lastAttacker} == -1);
        CHECK(int{w.karts[2].health} == 80);
        CHECK(int{w.karts[2].lastAttacker} == 0);
    }
}
} // TEST_SUITE("sim/rockets")
