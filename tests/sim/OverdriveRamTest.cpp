// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M6 Task 11: Overdrive's rams (D14), through the whole combat tick under v1MatchRules. A kart in Overdrive pushes a
// lethal Ram on every touching kart that is not in Overdrive, and is itself immune (applyDamage, Task 1). So it wrecks
// a plain kart and a spiked one, nobody dies when two meet, and a shield beats it. Its top speed is 1.45 times.
#include "core/FpEnv.hpp"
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
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <cstdint>
#include <doctest/doctest.h>

using namespace kr::sim;
using kr::test::KartInputs;
using kr::test::planarSpeed;
using kr::test::provingGroundsWorld;

namespace {

// A v1 match on Proving Grounds with only the karts a case puts in it, side by side on the open floor, clear of the
// loot points (WholeTickCombatTest's rig).
struct Rig {
    Simulation sim{provingGroundsWorld(), HandlingDef{}, 1, v1MatchRules()};
    EventBuffer events;

    // A live kart at rest, `x` m east of the open site's centre, 20 m north, facing +z.
    void put(uint8_t seat, float x)
    {
        placeKart(sim.state().karts[seat], sim.handling(), {proving::kOpenX + x, rideHeight(sim.handling()), 20.0f},
                  0.0f, 0.0f);
    }

    void give(uint8_t seat, WeaponKind kind, uint8_t ammo, uint16_t cooldown)
    {
        KartState& k = sim.state().karts[seat];
        k.weapon = static_cast<uint8_t>(kind);
        k.ammo = ammo;
        k.weaponCooldown = cooldown;
    }

    // Well inside their active time (ammo 0, the cooldown running).
    void overdrive(uint8_t seat) { give(seat, WeaponKind::Overdrive, 0, 100); }
    void spike(uint8_t seat) { give(seat, WeaponKind::SpikeRing, 0, 100); }

    void step()
    {
        events.clear();
        sim.step(KartInputs{}, events);
    }

    [[nodiscard]] const KartState& kart(uint8_t seat) const { return sim.state().karts[seat]; }
    [[nodiscard]] int score(uint8_t seat) const { return sim.state().match.seats[seat].score; }

    [[nodiscard]] int wrecks() const
    {
        return static_cast<int>(
            std::ranges::count_if(events.view(), [](const SimEvent& e) { return e.kind == EventKind::KartWrecked; }));
    }

    // The tick's one KartWrecked names `victim`, credits `attacker` and gives the cause Ram.
    void checkRammed(uint8_t victim, uint8_t attacker) const
    {
        REQUIRE(wrecks() == 1);
        const auto e =
            std::ranges::find_if(events.view(), [](const SimEvent& ev) { return ev.kind == EventKind::KartWrecked; });
        CHECK(int{e->seatA} == victim);
        CHECK(int{e->seatB} == attacker);
        CHECK(int{e->reserved} == static_cast<int>(DamageCause::Ram));
    }
};

// Full throttle along a long clear lane of the open floor, heading +z, with Overdrive pressed on the first tick when
// `overdrive`: the fastest planar speed while it is on (or over the whole run without it), and the ticks it was on.
struct TopSpeed {
    float top = 0.0f;
    int activeTicks = 0;
};

[[nodiscard]] TopSpeed driveFlatOut(bool overdrive)
{
    Simulation sim(provingGroundsWorld(), HandlingDef{}, 1, v1MatchRules());
    placeKart(sim.state().karts[0], sim.handling(), {proving::kOpenX, rideHeight(sim.handling()), -220.0f}, 0.0f, 0.0f);
    KartState& k = sim.state().karts[0];
    if (overdrive) {
        k.weapon = static_cast<uint8_t>(WeaponKind::Overdrive);
        k.ammo = weaponDef(WeaponKind::Overdrive).ammo;
    }
    EventBuffer events;
    TopSpeed result;
    for (int t = 0; t < 300; ++t) {
        KartInputs inputs{};
        const bool press = overdrive && t == 0;
        inputs[0] = InputCmd{0, 127, press ? static_cast<uint8_t>(kFireHeld | kFirePressed) : uint8_t{0}, 0};
        events.clear();
        sim.step(inputs, events);
        if (!overdrive || overdriveActive(k)) {
            result.activeTicks += overdrive ? 1 : 0;
            result.top = std::max(result.top, planarSpeed(k));
        }
    }
    CHECK(k.position.z > -220.0f + 80.0f); // it drove along +z, on the floor
    return result;
}

} // namespace

TEST_SUITE("sim/overdrive-ram") {
TEST_CASE("Overdrive against a plain kart wrecks the plain kart (Ram, credited), whichever seat is in Overdrive")
{
    for (const uint8_t od : {0, 1}) {
        CAPTURE(int{od});
        const auto plain = static_cast<uint8_t>(1 - od);
        Rig rig;
        rig.put(0, 0.0f);
        rig.put(1, 0.85f); // side by side, the capsules touching
        rig.overdrive(od);
        rig.step();
        rig.checkRammed(plain, od);
        CHECK(rig.kart(plain).life == LifeState::Wrecked);
        CHECK(rig.kart(od).life == LifeState::Driving);
        CHECK(int{rig.kart(od).health} == kMaxHealth);
        CHECK(rig.score(od) == 1);
    }
}

TEST_CASE("Overdrive against a Spike Ring: the spiked kart is wrecked and the Overdrive kart is untouched")
{
    Rig rig;
    rig.put(0, 0.0f);
    rig.put(1, 0.85f);
    rig.spike(0);
    rig.overdrive(1);
    rig.step();
    rig.checkRammed(0, 1);
    CHECK(rig.kart(0).life == LifeState::Wrecked);
    CHECK(rig.kart(1).life == LifeState::Driving);
    CHECK(int{rig.kart(1).health} == kMaxHealth);
    CHECK(rig.kart(1).lastAttacker == -1); // the spike's ram is dropped, with no credit
    CHECK(rig.score(0) == 0);
}

TEST_CASE("Overdrive against Overdrive: no ram entry either way, and nobody dies over many touching ticks")
{
    Rig rig;
    rig.put(0, 0.0f);
    rig.put(1, 0.85f);
    rig.overdrive(0);
    rig.overdrive(1);
    {
        const kr::core::ScopedSimFpState fpState;
        DamageList d;
        collectRams(rig.sim.state(), 1u, {}, d); // bit 0: the pair (0, 1) touching
        CHECK(d.count == 0);
        rig.give(1, WeaponKind::Overdrive, 1, 0); // the control: held, not pressed, so plain
        collectRams(rig.sim.state(), 1u, {}, d);
        CHECK(d.count == 1);
        rig.overdrive(1);
    }
    for (int t = 0; t < 30; ++t) {
        rig.step();
        CHECK(rig.wrecks() == 0);
    }
    CHECK(rig.kart(0).life == LifeState::Driving);
    CHECK(rig.kart(1).life == LifeState::Driving);
    CHECK(rig.score(0) == 0);
    CHECK(rig.score(1) == 0);
}

TEST_CASE("Overdrive against a shielded kart: nobody is wrecked and nobody is credited")
{
    Rig rig;
    rig.put(0, 0.0f);
    rig.put(1, 0.85f);
    rig.overdrive(0);
    rig.sim.state().karts[1].invulnTicks = 120;
    rig.step();
    CHECK(rig.wrecks() == 0);
    CHECK(rig.kart(1).life == LifeState::Driving);
    CHECK(int{rig.kart(1).health} == kMaxHealth);
    CHECK(rig.kart(1).lastAttacker == -1);
    CHECK(rig.score(0) == 0);
}

TEST_CASE("Overdrive's top speed on the flat is 1.45 times the plain one (a 300-tick drive)")
{
    const TopSpeed od = driveFlatOut(true);
    const TopSpeed plain = driveFlatOut(false);
    MESSAGE("Overdrive top " << od.top << " m/s over " << od.activeTicks << " active ticks; plain top " << plain.top);
    CHECK(od.activeTicks == 299);
    CHECK(plain.top >= 19.5f);
    CHECK(plain.top <= 20.5f);
    CHECK(od.top >= 28.5f); // 1.45 x 20 = 29
    CHECK(od.top <= 29.5f);
}
} // TEST_SUITE("sim/overdrive-ram")
