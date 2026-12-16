// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M6 Task 10: Overdrive's immunity (D14) against the projectile weapons, through the whole combat tick under
// v1MatchRules: a kart in Overdrive takes no damage from a rocket, a mine or a shell, and gives no credit. And the
// determinism of a v1 run with the Boomer, the Frost Blaster and Overdrive in it.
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
#include "sim/tools/ScriptedDriver.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>

using namespace kr::sim;
using kr::test::KartInputs;

namespace {

// A v1 match on Proving Grounds with only the karts a case puts in it, on the open floor.
struct Rig {
    Simulation sim{kr::test::provingGroundsWorld(), HandlingDef{}, 1, v1MatchRules()};
    EventBuffer events;
    int hitsOnSeat1 = 0, wrecks = 0;

    // A live kart at rest, `x` m east of the open site's centre and `z` m north, facing +z.
    void put(uint8_t seat, float x, float z)
    {
        placeKart(kart(seat), sim.handling(), {proving::kOpenX + x, rideHeight(sim.handling()), z}, 0.0f, 0.0f);
    }
    void give(uint8_t seat, WeaponKind kind, uint8_t ammo, uint16_t cooldown)
    {
        kart(seat).weapon = static_cast<uint8_t>(kind);
        kart(seat).ammo = ammo;
        kart(seat).weaponCooldown = cooldown;
    }
    void step(const KartInputs& inputs = {})
    {
        events.clear();
        sim.step(inputs, events);
        for (const SimEvent& e : events.view()) {
            hitsOnSeat1 += e.kind == EventKind::EntityHitKart && e.seatA == 1 ? 1 : 0;
            wrecks += e.kind == EventKind::KartWrecked ? 1 : 0;
        }
    }
    [[nodiscard]] KartState& kart(uint8_t seat) { return sim.state().karts[seat]; }
};

// The combat scenario's eight karts with the new projectile weapons and Overdrive: seats 0-2 a Boomer, 3-5 a Frost
// Blaster, 6-7 Overdrive. The scripted drivers' tap is a press, then a release with charge 1.
void setUpM6Weapons(Simulation& simulation, Site site)
{
    kr::test::setUpCombatScenario(simulation, site);
    constexpr std::array<WeaponKind, 3> kWeapons{WeaponKind::Boomer, WeaponKind::FrostBlaster, WeaponKind::Overdrive};
    for (std::size_t seat = 0; seat < kMaxKarts; ++seat) {
        const WeaponKind kind = kWeapons[std::min<std::size_t>(seat / 3, 2)];
        simulation.state().karts[seat].weapon = static_cast<uint8_t>(kind);
        simulation.state().karts[seat].ammo = weaponDef(kind).ammo;
    }
}

} // namespace

TEST_SUITE("sim/overdrive-damage") {
TEST_CASE("a kart in Overdrive takes no damage from a rocket, a mine or a shell, and gives no credit")
{
    const auto checkUnharmed = [](Rig& rig) {
        CHECK(rig.hitsOnSeat1 >= 1); // it really was hit
        CHECK(rig.wrecks == 0);
        CHECK(rig.kart(1).life == LifeState::Driving);
        CHECK(int{rig.kart(1).health} == kMaxHealth);
        CHECK(int{rig.kart(1).lastAttacker} == -1);
        CHECK(rig.sim.state().match.seats[0].score == 0);
    };
    KartInputs press{};
    press[0] = {0, 0, kFireHeld | kFirePressed, 0};

    SUBCASE("a rocket")
    {
        Rig rig;
        rig.put(0, 0.0f, -10.0f);
        rig.give(0, WeaponKind::TriRockets, 3, 0);
        rig.put(1, 0.0f, 0.0f);
        rig.give(1, WeaponKind::Overdrive, 0, 200);
        rig.step(press);
        for (int t = 0; t < 40; ++t) {
            rig.step();
        }
        checkUnharmed(rig);
    }
    SUBCASE("a mine")
    {
        Rig rig;
        rig.put(0, 0.0f, 0.0f);
        rig.give(0, WeaponKind::PocketMines, 3, 0);
        rig.put(1, 0.0f, -2.6f); // its nose under the drop point, 1.6 m behind seat 0's centre
        rig.give(1, WeaponKind::Overdrive, 0, 200);
        rig.step(press);
        rig.step();
        checkUnharmed(rig);
    }
    SUBCASE("a shell")
    {
        Rig rig;
        rig.put(0, 0.0f, -20.0f);
        rig.give(0, WeaponKind::Boomer, 4, 0);
        rig.put(1, 0.0f, -20.0f + 1.5f + boomerRange(30)); // where the shell comes down
        KartInputs hold{}; // M7: the charge is the 30 ticks held, whatever the release says
        for (int t = 0; t < 30; ++t) {
            hold[0].buttons = static_cast<uint8_t>(t == 0 ? kFireHeld | kFirePressed : kFireHeld);
            rig.step(hold);
        }
        rig.give(1, WeaponKind::Overdrive, 0, 200);
        KartInputs release{};
        release[0] = {0, 0, kFireReleased, 30};
        rig.step(release);
        for (int t = 0; t < 180; ++t) {
            rig.step();
        }
        checkUnharmed(rig);
    }
}

TEST_CASE("two 600-tick v1 runs with the Boomer, the Frost Blaster and Overdrive are equal, tick by tick")
{
    const kr::test::MixedScenarioRun a =
        kr::test::driveMixedScenario(Site::Open, 600, 30, 1, v1MatchRules(), setUpM6Weapons);
    const kr::test::MixedScenarioRun b =
        kr::test::driveMixedScenario(Site::Open, 600, 30, 1, v1MatchRules(), setUpM6Weapons);
    CHECK(a.hashes == b.hashes);
    CHECK(a.tape == b.tape);
    CHECK(a.eventsOfKind == b.eventsOfKind);
    CHECK(a.everySortedAndStamped);
    CHECK(a.eventsOfKind[static_cast<std::size_t>(EventKind::EntitySpawned)] > 0); // shells and frost shots flew
    MESSAGE("v1 run: " << a.eventsOfKind[static_cast<std::size_t>(EventKind::EntitySpawned)] << " spawns, "
                       << a.eventsOfKind[static_cast<std::size_t>(EventKind::EntityHitKart)] << " kart hits, "
                       << a.eventsOfKind[static_cast<std::size_t>(EventKind::KartWrecked)] << " wrecks");
}
} // TEST_SUITE("sim/overdrive-damage")
