// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Frost Blaster and the freeze (M6 Task 10; D12, D13): a shot arms on the muzzle for M3's 6-tick wind-up, then
// flies straight at 45 m/s; a hit takes 10 and freezes a surviving, unshielded kart for 150 ticks, the hit tick's
// included. A frozen kart neither drives nor fires, and any hit (a bump's amount-0 entry included) shatters it: cause
// Shatter, credited to the hitter. Through the whole combat tick, under v1MatchRules, on Proving Grounds' open floor.
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/EntityState.hpp"
#include "sim/world/ProvingGrounds.hpp"
#include "support/MathTestSupport.hpp"

#include <algorithm>
#include <cstdint>
#include <doctest/doctest.h>

using namespace kr::sim;
using kr::core::Vec3;
using kr::test::KartInputs;
using kr::test::nearlyEqual;
using kr::test::planarSpeed;

namespace {

constexpr InputCmd kPress{0, 0, kFireHeld | kFirePressed, 0};

// A v1 match on Proving Grounds with only the karts a case puts in it, on the open floor.
struct Rig {
    Simulation sim{kr::test::provingGroundsWorld(), HandlingDef{}, 1, v1MatchRules()};
    EventBuffer events;
    int wrecks = 0;
    SimEvent lastWreck{};

    // A live kart, `x` m east of the open site's centre and `z` m north, facing +z at `speed`.
    void put(uint8_t seat, float x, float z, float speed = 0.0f)
    {
        placeKart(kart(seat), sim.handling(), {proving::kOpenX + x, rideHeight(sim.handling()), z}, 0.0f, speed);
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
        for (const SimEvent& e : events.view()) {
            if (e.kind == EventKind::KartWrecked) {
                ++wrecks;
                lastWreck = e;
            }
        }
    }
    // Seat 0 presses fire once, then the world runs until seat 1's health or life changes (at most `ticks`).
    void shootSeat1(int ticks = 60)
    {
        KartInputs inputs{};
        inputs[0] = kPress;
        const KartState before = kart(1);
        step(inputs);
        for (int t = 0; t < ticks && kart(1).health == before.health && kart(1).life == before.life; ++t) {
            step();
        }
    }
    [[nodiscard]] KartState& kart(uint8_t seat) { return sim.state().karts[seat]; }
};

} // namespace

TEST_SUITE("sim/frost") {
TEST_CASE("a frost shot flies straight at 45 m/s after its wind-up; a hit takes 10 and freezes for 150 ticks")
{
    Rig rig;
    rig.put(0, 0.0f, -10.0f);
    rig.give(0, WeaponKind::FrostBlaster);
    rig.put(1, 0.0f, 5.0f);
    KartInputs inputs{};
    inputs[0] = kPress;
    rig.step(inputs);
    REQUIRE(rig.sim.state().entityCount == 1);
    const EntityState& shot = rig.sim.state().entities[0];
    CHECK(shot.kind == EntityKind::FrostShot);
    for (int t = 1; t < 7; ++t) { // the press tick and 5 more ride the muzzle; the 7th launches
        CHECK(shot.flags == kEntityArming);
        rig.step();
    }
    REQUIRE(rig.sim.state().entityCount == 1);
    CHECK(shot.flags == 0);
    CHECK(nearlyEqual(shot.velocity, Vec3{0.0f, 0.0f, 45.0f} + rig.kart(0).velocity, 1e-3f));

    int flight = 0;
    while (rig.kart(1).health == kMaxHealth && flight < 60) {
        rig.step();
        ++flight;
    }
    MESSAGE("the shot met a kart 15 m ahead " << flight + 1 << " ticks after its launch");
    CHECK(int{rig.kart(1).health} == kMaxHealth - 10);
    CHECK(int{rig.kart(1).lastAttacker} == 0);
    CHECK(rig.kart(1).freezeTicks == 149); // 150, counted once by the hit tick's own timers
    CHECK(rig.wrecks == 0);
    for (int t = 0; t < 148; ++t) {
        rig.step();
    }
    CHECK(frozen(rig.kart(1)));
    rig.step();
    CHECK_FALSE(frozen(rig.kart(1)));
}

TEST_CASE("a frozen kart neither drives nor fires; thawed, it does both")
{
    Rig rig;
    rig.put(0, 0.0f, -10.0f);
    rig.give(0, WeaponKind::FrostBlaster);
    rig.put(1, 0.0f, 5.0f);
    rig.give(1, WeaponKind::TriRockets);
    rig.shootSeat1();
    REQUIRE(frozen(rig.kart(1)));
    REQUIRE(rig.sim.state().entityCount == 0);

    KartInputs inputs{};
    inputs[1] = {0, 127, kFireHeld | kFirePressed, 0}; // full throttle, and a press every tick
    while (frozen(rig.kart(1))) {
        rig.step(inputs);
        CHECK(planarSpeed(rig.kart(1)) < 0.05f);
    }
    CHECK(int{rig.kart(1).ammo} == 3);
    CHECK(rig.sim.state().entityCount == 0);

    rig.step(inputs);
    CHECK(int{rig.kart(1).ammo} == 2);
    CHECK(rig.sim.state().entityCount == 1);
    CHECK(planarSpeed(rig.kart(1)) > 0.05f);
}

TEST_CASE("a second frost shot, a rocket or a bump on a frozen kart shatters it: cause Shatter, credited")
{
    for (const WeaponKind weapon : {WeaponKind::FrostBlaster, WeaponKind::TriRockets}) {
        CAPTURE(static_cast<int>(weapon));
        Rig rig;
        rig.put(0, 0.0f, -10.0f);
        rig.give(0, weapon);
        rig.put(1, 0.0f, 5.0f);
        rig.kart(1).freezeTicks = 150;
        rig.shootSeat1();
        CHECK(rig.kart(1).life == LifeState::Wrecked);
        CHECK(rig.kart(1).freezeTicks == 0);
        CHECK(rig.wrecks == 1);
        CHECK(rig.lastWreck.seatA == 1);
        CHECK(rig.lastWreck.seatB == 0);
        CHECK(rig.lastWreck.reserved == static_cast<uint8_t>(DamageCause::Shatter));
        CHECK(int{rig.sim.state().match.seats[0].score} == 1);
    }

    Rig bump; // seat 2 coasts into frozen seat 1 from behind
    bump.put(1, 0.0f, 0.0f);
    bump.kart(1).freezeTicks = 150;
    bump.put(2, 0.0f, -5.0f, 8.0f);
    for (int t = 0; t < 60 && bump.wrecks == 0; ++t) {
        bump.step();
    }
    CHECK(bump.kart(1).life == LifeState::Wrecked);
    CHECK(bump.wrecks == 1);
    CHECK(bump.lastWreck.seatA == 1);
    CHECK(bump.lastWreck.seatB == 2);
    CHECK(bump.lastWreck.reserved == static_cast<uint8_t>(DamageCause::Shatter));
    CHECK(int{bump.sim.state().match.seats[2].score} == 1);
    CHECK(bump.kart(2).life == LifeState::Driving);
}

TEST_CASE("a shield blocks the freeze, and a frost shot that wrecks leaves no freeze")
{
    Rig shielded;
    shielded.put(0, 0.0f, -10.0f);
    shielded.give(0, WeaponKind::FrostBlaster);
    shielded.put(1, 0.0f, 5.0f);
    shielded.kart(1).invulnTicks = 120;
    KartInputs inputs{};
    inputs[0] = kPress;
    shielded.step(inputs);
    int hits = 0;
    for (int t = 0; t < 40; ++t) {
        shielded.step();
        hits += static_cast<int>(std::ranges::count_if(
            shielded.events.view(), [](const SimEvent& e) { return e.kind == EventKind::EntityHitKart; }));
    }
    CHECK(hits == 1);
    CHECK(int{shielded.kart(1).health} == kMaxHealth);
    CHECK_FALSE(frozen(shielded.kart(1)));

    Rig lethal;
    lethal.put(0, 0.0f, -10.0f);
    lethal.give(0, WeaponKind::FrostBlaster);
    lethal.put(1, 0.0f, 5.0f);
    lethal.kart(1).health = 10;
    lethal.shootSeat1();
    CHECK(lethal.kart(1).life == LifeState::Wrecked);
    CHECK(lethal.lastWreck.reserved == static_cast<uint8_t>(DamageCause::Frost));
    CHECK_FALSE(frozen(lethal.kart(1)));
}
} // TEST_SUITE("sim/frost")
