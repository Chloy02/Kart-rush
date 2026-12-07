// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// ADR-004's two phases, through the whole combat tick (Simulation::step, so stepWorld's phase order is what is
// tested): every hit of a tick is collected before any is applied, so a kart wrecked this tick still fires this tick,
// and a same-tick trade kills and credits both (wave-A review M3). The phase suites call applyDamage and the weapons
// directly; only these cases would see, say, applyDamage moved before fireWeapons.
#include "sim/Events.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <cstdint>
#include <doctest/doctest.h>

using namespace kr::sim;
using kr::test::KartInputs;
using kr::test::provingGroundsWorld;

namespace {

constexpr InputCmd kPress{0, 0, kFireHeld | kFirePressed, 0};

[[nodiscard]] MatchRules combatRules()
{
    MatchRules rules;
    rules.combat = true;
    return rules;
}

// A combat match on Proving Grounds with only the karts a case puts in it, on the open floor.
struct Rig {
    Simulation sim{provingGroundsWorld(), HandlingDef{}, 1, combatRules()};
    EventBuffer events;

    // A live kart at rest, `x` m east of the open site's centre and `z` m north, facing +z.
    void put(uint8_t seat, float x, float z)
    {
        placeKart(sim.state().karts[seat], sim.handling(), {proving::kOpenX + x, rideHeight(sim.handling()), z}, 0.0f,
                  0.0f);
    }

    void give(uint8_t seat, WeaponKind kind, uint8_t ammo, uint16_t cooldown)
    {
        KartState& k = sim.state().karts[seat];
        k.weapon = static_cast<uint8_t>(kind);
        k.ammo = ammo;
        k.weaponCooldown = cooldown;
    }

    // A Spike Ring well inside its 360 active ticks (D5: ammo 0, the cooldown running).
    void spike(uint8_t seat) { give(seat, WeaponKind::SpikeRing, 0, 100); }

    void step(const KartInputs& inputs = {})
    {
        events.clear();
        sim.step(inputs, events);
    }

    [[nodiscard]] int count(EventKind kind) const
    {
        return static_cast<int>(
            std::ranges::count_if(events.view(), [kind](const SimEvent& e) { return e.kind == kind; }));
    }

    [[nodiscard]] const WorldState& state() const { return sim.state(); }
};

} // namespace

TEST_SUITE("sim/whole-tick") {
TEST_CASE("Spike Ring against Spike Ring wrecks both karts and credits both")
{
    Rig rig;
    rig.put(0, 0.0f, 0.0f);
    rig.put(1, 0.85f, 0.0f); // side by side, the capsules touching
    rig.spike(0);
    rig.spike(1);
    rig.step();
    CHECK(rig.state().karts[0].life == LifeState::Wrecked);
    CHECK(rig.state().karts[1].life == LifeState::Wrecked);
    CHECK(int{rig.state().match.seats[0].score} == 1);
    CHECK(int{rig.state().match.seats[1].score} == 1);
    CHECK(rig.count(EventKind::KartWrecked) == 2);
}

TEST_CASE("a kart rammed in the tick it presses Tri-Rockets still spawns its rocket")
{
    Rig rig;
    rig.put(0, 0.0f, 0.0f);  // presses fire
    rig.put(1, 0.85f, 0.0f); // spiked, touching it
    rig.put(2, 0.0f, 8.0f);  // 8 m ahead
    rig.give(0, WeaponKind::TriRockets, 3, 0);
    rig.spike(1);
    KartInputs inputs{};
    inputs[0] = kPress;
    rig.step(inputs);
    CHECK(rig.state().karts[0].life == LifeState::Wrecked);
    CHECK(int{rig.state().match.seats[1].score} == 1);
    CHECK(rig.count(EventKind::EntitySpawned) == 1);
    REQUIRE(rig.state().entityCount == 1);
    CHECK(rig.state().entities[0].kind == EntityKind::Rocket);
    CHECK(int{rig.state().entities[0].ownerSeat} == 0);
}

TEST_CASE("a kart rammed in the tick its Stinger fires still lands the round, which wrecks a 1-HP target")
{
    Rig rig;
    rig.put(0, 0.0f, 0.0f);  // presses fire: round 0 fires this tick
    rig.put(1, 0.85f, 0.0f); // spiked, touching it
    rig.put(2, 0.0f, 5.0f);  // 5 m dead ahead: a full-damage round
    rig.give(0, WeaponKind::Stinger, kStingerRounds, 0);
    rig.spike(1);
    rig.sim.state().karts[2].health = 1;
    KartInputs inputs{};
    inputs[0] = kPress;
    rig.step(inputs);
    CHECK(rig.state().karts[0].life == LifeState::Wrecked);
    CHECK(rig.state().karts[2].life == LifeState::Wrecked);
    CHECK(int{rig.state().match.seats[0].score} == 1); // the round's credit
    CHECK(int{rig.state().match.seats[1].score} == 1); // the ram's
    CHECK(rig.count(EventKind::KartWrecked) == 2);
}

TEST_CASE("a Stinger trade: two 1-HP karts face to face fire round 0 in one tick, and both are wrecked and credited")
{
    // Seat 1 fires after seat 0 in fireWeapons' seat order: only a hit applied before the tick's end would stop it.
    Rig rig;
    rig.put(0, 0.0f, 0.0f);
    rig.put(1, 0.0f, 5.0f);
    KartState& facing = rig.sim.state().karts[1];
    placeKart(facing, rig.sim.handling(), facing.position, 3.14159265f, 0.0f); // turned to face seat 0
    for (const uint8_t seat : {0, 1}) {
        rig.give(seat, WeaponKind::Stinger, kStingerRounds, 0);
        rig.sim.state().karts[seat].health = 1;
    }
    KartInputs inputs{};
    inputs[0] = inputs[1] = kPress;
    rig.step(inputs);
    CHECK(rig.state().karts[0].life == LifeState::Wrecked);
    CHECK(rig.state().karts[1].life == LifeState::Wrecked);
    CHECK(int{rig.state().match.seats[0].score} == 1);
    CHECK(int{rig.state().match.seats[1].score} == 1);
    CHECK(rig.count(EventKind::KartWrecked) == 2);
}
} // TEST_SUITE("sim/whole-tick")
