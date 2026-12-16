// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Boomer (M6 Task 10; D12): a released shell arms on the muzzle for M3's 6-tick wind-up, then is lobbed at 45° at
// sqrt(g·R) for its charge's range R. A direct hit is lethal (cause Shell); a blast splashes 45 on every other kart
// within 4 m of its chassis surface, never the owner. Through the whole combat tick, under v1MatchRules, on Proving
// Grounds' open floor.
#include "core/FpEnv.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchPhases.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/EntityState.hpp"
#include "sim/world/EntityStore.hpp"
#include "sim/world/ProvingGrounds.hpp"
#include "support/MathTestSupport.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <doctest/doctest.h>

using namespace kr::sim;
using kr::core::ScopedSimFpState;
using kr::core::Vec3;
using kr::test::KartInputs;
using kr::test::nearlyEqual;

namespace {

// A v1 match on Proving Grounds with only the karts a case puts in it, on the open floor.
struct Rig {
    Simulation sim{kr::test::provingGroundsWorld(), HandlingDef{}, 1, v1MatchRules()};
    EventBuffer events;

    // A live kart at rest, `x` m east of the open site's centre and `z` m north, facing +z.
    void put(uint8_t seat, float x, float z)
    {
        placeKart(kart(seat), sim.handling(), {proving::kOpenX + x, rideHeight(sim.handling()), z}, 0.0f, 0.0f);
    }
    void give(uint8_t seat, WeaponKind kind)
    {
        kart(seat).weapon = static_cast<uint8_t>(kind);
        kart(seat).ammo = weaponDef(kind).ammo;
    }
    void step(const KartInputs& inputs = {})
    {
        events.clear();
        sim.step(inputs, events);
    }
    // A shell already in flight from seat 0, as the entity phase sees one after its launch.
    void flyingShell(Vec3 position, Vec3 velocity)
    {
        const ScopedSimFpState fpState;
        SpawnRequest r;
        r.kind = EntityKind::Shell;
        r.position = position;
        r.velocity = velocity;
        static_cast<void>(spawnEntity(sim.state(), r, events));
    }
    [[nodiscard]] KartState& kart(uint8_t seat) { return sim.state().karts[seat]; }
    [[nodiscard]] int count(EventKind kind) const
    {
        return static_cast<int>(
            std::ranges::count_if(events.view(), [kind](const SimEvent& e) { return e.kind == kind; }));
    }
};

[[nodiscard]] InputCmd release(uint8_t charge)
{
    return {0, 0, kFireReleased, charge};
}

// Seat 0 holds fire for `ticks` ticks (a press, then kFireHeld), then releases claiming `claimed`.
void holdThenRelease(Rig& rig, int ticks, uint8_t claimed)
{
    KartInputs inputs{};
    for (int t = 0; t < ticks; ++t) {
        inputs[0].buttons = static_cast<uint8_t>(t == 0 ? kFireHeld | kFirePressed : kFireHeld);
        rig.step(inputs);
    }
    inputs[0] = release(claimed);
    rig.step(inputs);
}

} // namespace

TEST_SUITE("sim/boomer") {
TEST_CASE("a shell arms on the muzzle, then lobs at 45° and lands within 1.5 m of boomerRange(charge), from rest")
{
    for (const uint8_t charge : {uint8_t{0}, uint8_t{30}, uint8_t{60}}) {
        CAPTURE(int{charge});
        Rig rig;
        rig.put(0, -10.0f, -20.0f); // 30 m of open floor ahead
        {
            const ScopedSimFpState fpState;
            fireShell(rig.sim.state(), 0, charge, rig.events);
        }
        REQUIRE(rig.sim.state().entityCount == 1);
        const EntityId id{rig.sim.state().entities[0].id};
        CHECK(rig.sim.state().entities[0].kind == EntityKind::Shell);
        CHECK(rig.sim.state().entities[0].flags == kEntityArming);
        const Vec3 launch = muzzle(rig.kart(0));

        for (int t = 0; t < 6; ++t) { // the release tick's included
            rig.step();
            const EntityState* e = findEntity(rig.sim.state(), id);
            REQUIRE(e != nullptr);
            CHECK(e->flags == kEntityArming);
            CHECK(nearlyEqual(e->position, muzzle(rig.kart(0)), 1e-3f));
        }
        rig.step(); // the launch
        const EntityState* e = findEntity(rig.sim.state(), id);
        REQUIRE(e != nullptr);
        CHECK(e->flags == 0);
        const float g = rig.sim.handling().gravity;
        const float leg = std::sqrt(g * boomerRange(charge)) * 0.70710678f; // each of the two 45° parts
        CHECK(nearlyEqual(std::hypot(e->velocity.x, e->velocity.z), leg, 0.02f));
        CHECK(nearlyEqual(e->velocity.y, leg - g * kDt, 0.02f)); // gravity's first tick is in

        Vec3 last = e->position;
        int flight = 1;
        bool landed = false;
        while (!landed && flight < 300) {
            rig.step();
            ++flight;
            CHECK(rig.count(EventKind::EntityHitKart) == 0);
            e = findEntity(rig.sim.state(), id);
            landed = e == nullptr;
            last = landed ? last : e->position;
        }
        REQUIRE(landed);
        CHECK(flight < 240); // on the floor, well before its lifetime runs out
        const float distance = std::hypot(last.x - launch.x, last.z - launch.z);
        MESSAGE("charge " << int{charge} << ": range " << boomerRange(charge) << " m, landed " << distance
                          << " m from the muzzle after " << flight << " ticks of flight");
        CHECK(std::fabs(distance - boomerRange(charge)) <= 1.5f);
    }
}

TEST_CASE("a released shell's direct hit wrecks the target: cause Shell, credited to the shooter")
{
    Rig rig;
    rig.put(0, 0.0f, -20.0f);
    rig.give(0, WeaponKind::Boomer);
    rig.put(1, 0.0f, -20.0f + 1.5f + boomerRange(30)); // its centre where the shell comes down
    holdThenRelease(rig, 30, 30);
    CHECK(int{rig.kart(0).ammo} == 3);
    int wrecks = 0;
    for (int t = 0; t < 240 && rig.kart(1).life == LifeState::Driving; ++t) {
        rig.step();
        for (const SimEvent& e : rig.events.view()) {
            if (e.kind == EventKind::KartWrecked) {
                ++wrecks;
                CHECK(int{e.seatA} == 1);
                CHECK(int{e.seatB} == 0);
                CHECK(e.reserved == static_cast<uint8_t>(DamageCause::Shell));
            }
        }
    }
    CHECK(wrecks == 1);
    CHECK(rig.kart(1).life == LifeState::Wrecked);
    CHECK(int{rig.sim.state().match.seats[0].score} == 1);
    CHECK(rig.kart(0).life == LifeState::Driving);
    CHECK(int{rig.kart(0).health} == kMaxHealth);
}

TEST_CASE("M7: a shell's charge is the sim's own count of the ticks fire was held, never the one the release claims")
{
    const auto fired = [](int heldTicks, uint8_t claimed) { // the shell's charge (aux's high byte), or -1: none
        Rig rig;
        rig.put(0, 0.0f, -20.0f);
        rig.give(0, WeaponKind::Boomer);
        holdThenRelease(rig, heldTicks, claimed);
        return rig.sim.state().entityCount == 1 ? rig.sim.state().entities[0].aux >> 8 : -1;
    };
    CHECK(fired(1, 60) == 1);    // a tap that claims a full charge gets a tap's
    CHECK(fired(30, 0) == 30);   // a hold that claims none gets its own
    CHECK(fired(30, 30) == 30);  // an honest one is unchanged
    CHECK(fired(0, 60) == -1);   // a release with no hold before it is nothing
    CHECK(fired(300, 1) == 255); // the count saturates
}

TEST_CASE("a shell on the arena splashes 45 within 4 m of a chassis surface, nothing at 4.5 m, and never its owner")
{
    Rig rig;
    const float r = rig.sim.handling().chassisRadius;
    // The blast is at (0, 0.3, 0): the shell's centre as it touches the floor. Each kart's axis runs along z through
    // the blast's z, 0.3 m higher, so its surface is hypot(x, 0.3) - r from the blast.
    rig.put(0, 0.0f, -3.0f);       // the owner, about 2 m away
    rig.put(1, 3.8f + r, 0.0f);    // about 3.81 m
    rig.put(2, -(4.5f + r), 0.0f); // about 4.51 m
    rig.flyingShell({proving::kOpenX, 0.6f, 0.0f}, {0.0f, -30.0f, 0.0f});
    rig.step();
    CHECK(rig.sim.state().entityCount == 0);
    CHECK(rig.count(EventKind::EntityHitKart) == 0);
    CHECK(int{rig.kart(1).health} == kMaxHealth - 45);
    CHECK(int{rig.kart(1).lastAttacker} == 0);
    CHECK(int{rig.kart(2).health} == kMaxHealth);
    CHECK(int{rig.kart(0).health} == kMaxHealth);
}

TEST_CASE("the per-owner projectile cap holds: a fifth shell evicts the owner's oldest")
{
    Rig rig;
    rig.put(0, 0.0f, 0.0f);
    const ScopedSimFpState fpState;
    for (int i = 0; i < 5; ++i) {
        fireShell(rig.sim.state(), 0, 30, rig.events);
    }
    CHECK(countOwned(rig.sim.state(), 0, EntityClass::Projectile) == 4);
    CHECK(rig.count(EventKind::EntityEvicted) == 1);
    CHECK(rig.count(EventKind::EntitySpawned) == 5);
}
} // TEST_SUITE("sim/boomer")
