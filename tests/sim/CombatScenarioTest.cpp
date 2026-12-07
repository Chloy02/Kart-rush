// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Spec §3's combat rules as scenarios (Task 13): a few karts on Proving Grounds' open floor, stepped through the whole
// combat tick (Simulation::step) for as many ticks as the rule needs. The one-tick cases of ADR-004's two phases,
// Spike against Spike among them, are WholeTickCombatTest.cpp's; the Stinger's rounds 0 and 1 at 20 m through the
// step (n read before the decrement, I2) are StingerTest.cpp's.
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/match/MatchState.hpp"
#include "sim/match/Standings.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/EntityCollision.hpp"
#include "sim/world/EntityState.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <doctest/doctest.h>
#include <iterator>
#include <vector>

using namespace kr::sim;
using kr::core::Vec3;
using kr::test::KartInputs;
using kr::test::provingGroundsWorld;

namespace {

constexpr InputCmd kPress{0, 0, kFireHeld | kFirePressed, 0};
constexpr float kPi = 3.14159265f;

[[nodiscard]] MatchRules combatRules()
{
    MatchRules rules;
    rules.combat = true;
    return rules;
}

// A combat match on Proving Grounds with only the karts a case puts in it, and every event the steps made.
struct Rig {
    explicit Rig(const MatchRules& rules = combatRules()) : sim(provingGroundsWorld(), HandlingDef{}, 1, rules) {}

    Simulation sim;
    std::vector<SimEvent> events;

    // A live kart `x` m east of the open site's centre and `z` m north, facing `yawRad` (0 is +z), at `speed`.
    void put(uint8_t seat, float x, float z, float yawRad = 0.0f, float speed = 0.0f)
    {
        placeKart(kart(seat), sim.handling(), {proving::kOpenX + x, rideHeight(sim.handling()), z}, yawRad, speed);
    }

    void give(uint8_t seat, WeaponKind kind, uint8_t ammo, uint16_t cooldown = 0)
    {
        kart(seat).weapon = static_cast<uint8_t>(kind);
        kart(seat).ammo = ammo;
        kart(seat).weaponCooldown = cooldown;
    }

    // One tick, with `inputs`.
    void step(const KartInputs& inputs = {})
    {
        EventBuffer buffer;
        sim.step(inputs, buffer);
        CHECK(buffer.dropped == 0);
        events.insert(events.end(), buffer.view().begin(), buffer.view().end());
    }

    // Seat `seat` presses fire on this tick, and nobody else does anything.
    void press(uint8_t seat)
    {
        KartInputs inputs{};
        inputs[seat] = kPress;
        step(inputs);
    }

    [[nodiscard]] KartState& kart(uint8_t seat) { return sim.state().karts[seat]; }
    [[nodiscard]] const MatchState& match() const { return sim.state().match; }
    [[nodiscard]] Tick tick() const { return sim.state().tick; }

    [[nodiscard]] std::vector<SimEvent> wrecks() const
    {
        std::vector<SimEvent> out;
        std::copy_if(events.begin(), events.end(), std::back_inserter(out),
                     [](const SimEvent& e) { return e.kind == EventKind::KartWrecked; });
        return out;
    }
};

[[nodiscard]] SimEvent wreck(Tick tick, uint8_t victim, uint8_t credited, DamageCause cause)
{
    return {tick, EventKind::KartWrecked, victim, credited, static_cast<uint8_t>(cause), 0};
}

} // namespace

TEST_SUITE("sim/combat-scenarios") {
TEST_CASE("a rocket trade: two karts' rockets wreck each other in one tick, and both are credited")
{
    Rig rig;
    rig.put(0, 0.0f, 0.0f, 0.0f); // facing +z
    rig.put(1, 0.0f, 12.0f, kPi); // 12 m north, facing it
    for (const uint8_t seat : {0, 1}) {
        rig.give(seat, WeaponKind::TriRockets, 3);
        rig.kart(seat).health = 40; // under one direct hit's 45
    }
    KartInputs both{};
    both[0] = both[1] = kPress;
    rig.step(both);
    for (int t = 0; t < 60 && rig.wrecks().empty(); ++t) {
        rig.step();
    }
    const std::vector<SimEvent> wrecks = rig.wrecks();
    REQUIRE(wrecks.size() == 2);
    const Tick at = wrecks[0].tick;
    CHECK(wrecks[0] == wreck(at, 0, 1, DamageCause::Rocket));
    CHECK(wrecks[1] == wreck(at, 1, 0, DamageCause::Rocket));
    for (const uint8_t seat : {0, 1}) {
        CHECK(rig.kart(seat).life == LifeState::Wrecked);
        CHECK(int{rig.match().seats[seat].score} == 1);
        CHECK(int{rig.match().seats[seat].deaths} == 1);
    }
}

TEST_CASE("a Spike Ring driven into a shielded kart: nobody is wrecked and nobody is credited")
{
    Rig rig;
    rig.put(0, 0.0f, 0.0f, 0.0f, 6.0f); // spiked, rolling north into seat 1
    rig.put(1, 0.0f, 3.5f);
    rig.give(0, WeaponKind::SpikeRing, 0, 300); // active (D5)
    rig.kart(1).invulnTicks = 120;
    KartInputs inputs{};
    inputs[0].throttle = 127;
    bool bumped = false;
    for (int t = 0; t < 60; ++t) {
        rig.step(inputs);
        bumped = bumped || (rig.kart(1).flags & kBumped) != 0;
    }
    CHECK(bumped); // the karts did meet
    CHECK(rig.kart(1).invulnTicks > 0);
    CHECK(rig.wrecks().empty());
    for (const uint8_t seat : {0, 1}) {
        CHECK(rig.kart(seat).life == LifeState::Driving);
        CHECK(int{rig.kart(seat).health} == kMaxHealth);
        CHECK(rig.match().seats[seat] == SeatScore{});
    }
    CHECK(int{rig.kart(1).lastAttacker} == -1);
}

TEST_CASE("a Pocket Mine is harmless to its owner, which reverses over it, and wrecks the next kart that touches it")
{
    Rig rig;
    rig.put(0, 0.0f, 0.0f);
    rig.give(0, WeaponKind::PocketMines, 3);
    rig.kart(0).health = 50;
    rig.press(0);
    for (int t = 0; t < 30; ++t) { // let it fall and rest
        rig.step();
    }
    REQUIRE(rig.sim.state().entityCount == 1);
    const EntityState mine = rig.sim.state().entities[0];
    REQUIRE(mine.kind == EntityKind::Mine);
    KartInputs reverse{};
    reverse[0].throttle = -127;
    float passed = 0.0f;
    for (int t = 0; t < 90; ++t) {
        rig.step(reverse);
        passed = std::max(passed, mine.position.z - rig.kart(0).position.z);
    }
    CHECK(passed > 2.0f); // the owner's chassis went over the mine and past it
    CHECK(int{rig.kart(0).health} == 50);
    CHECK(rig.sim.state().entityCount == 1);

    // Another kart rolled onto the same mine is wrecked by it (100), credited to the owner.
    rig.put(1, mine.position.x - proving::kOpenX, mine.position.z + 3.0f, kPi, 5.0f);
    for (int t = 0; t < 60 && rig.wrecks().empty(); ++t) {
        rig.step();
    }
    REQUIRE(rig.wrecks().size() == 1);
    CHECK(rig.wrecks()[0] == wreck(rig.wrecks()[0].tick, 1, 0, DamageCause::Mine));
    CHECK(rig.sim.state().entityCount == 0);
}

TEST_CASE("a Stinger at 5 m wrecks a 100-HP kart with its 100th round, on tick 297 of the burst")
{
    Rig rig;
    rig.put(0, 0.0f, 0.0f);
    rig.put(1, 0.0f, 5.0f);
    rig.give(0, WeaponKind::Stinger, kStingerRounds);
    rig.press(0); // round 0, on tick 0
    while (rig.tick() < 297) {
        rig.step();
    }
    CHECK(int{rig.kart(1).health} == 1); // 99 rounds of 1 HP each
    CHECK(rig.kart(1).life == LifeState::Driving);
    rig.step(); // round 99: the 100th
    REQUIRE(rig.wrecks().size() == 1);
    CHECK(rig.wrecks()[0] == wreck(297, 1, 0, DamageCause::Stinger));
    CHECK(rig.kart(1).life == LifeState::Wrecked);
    CHECK(int{rig.match().seats[0].score} == 1);
}

TEST_CASE("a void death within 3 s of a bump is credited to the bumper")
{
    Rig rig;
    rig.put(0, 0.0f, 0.0f, 0.0f, 8.0f); // rolling into seat 1
    rig.put(1, 0.0f, 3.0f);
    for (int t = 0; t < 30 && rig.events.empty(); ++t) {
        rig.step();
    }
    REQUIRE_FALSE(rig.events.empty());
    REQUIRE(rig.events[0].kind == EventKind::KartBump);
    const Tick bump = rig.events[0].tick;
    CHECK(int{rig.kart(1).lastAttacker} == 0);

    // 2.5 s later seat 1 has gone over an edge, and is about to cross the kill height.
    while (rig.tick() < bump + 150) {
        rig.step();
    }
    rig.kart(1).position.y = kEntityKillHeight + 0.1f;
    rig.kart(1).velocity = {0.0f, -20.0f, 0.0f};
    const Tick fall = rig.tick();
    rig.step();
    REQUIRE(rig.wrecks().size() == 1);
    CHECK(rig.wrecks()[0] == wreck(fall, 1, 0, DamageCause::Void));
    CHECK(int{rig.match().seats[0].score} == 1);
    CHECK(int{rig.match().seats[1].deaths} == 1);
}

TEST_CASE("the whole chain: a box, the fire, a wreck credited, and the respawn 3 s later, shielded and whole")
{
    MatchRules rules = combatRules();
    rules.lootWeights = {0, 1, 0, 0, 0}; // every box gives a Stinger, so the case can aim it
    Rig rig(rules);
    const Vec3 box = provingGrounds().lootPoints[0];
    rig.put(0, box.x - proving::kOpenX, box.z);        // on box 0, facing north
    rig.put(1, box.x - proving::kOpenX, box.z + 5.0f); // 5 m ahead
    rig.step();
    REQUIRE(rig.events.size() == 1);
    CHECK(rig.events[0].kind == EventKind::LootPicked);
    CHECK(rig.kart(0).weapon == static_cast<uint8_t>(WeaponKind::Stinger));
    CHECK_FALSE(lootReady(rig.match(), 0, rig.tick()));

    rig.press(0);
    while (rig.wrecks().empty() && rig.tick() < 400) {
        rig.step();
    }
    REQUIRE(rig.wrecks().size() == 1);
    const Tick wrecked = rig.wrecks()[0].tick;
    CHECK(rig.wrecks()[0] == wreck(wrecked, 1, 0, DamageCause::Stinger));
    const uint8_t spawn = rig.match().seats[1].respawnPoint;
    while (rig.tick() < wrecked + 180) {
        CHECK(rig.kart(1).life == LifeState::Wrecked);
        rig.step();
    }
    const KartState& back = rig.kart(1);
    CHECK(back.life == LifeState::Driving);
    CHECK(int{back.health} == kMaxHealth);
    CHECK(back.invulnTicks == rules.shieldTicks);
    const Vec3 at = provingGrounds().spawns[spawn].ground;
    CHECK(std::abs(back.position.x - at.x) < 0.01f);
    CHECK(std::abs(back.position.z - at.z) < 0.01f);
    CHECK(int{rig.match().seats[0].score} == 1);
    CHECK(int{rig.match().seats[1].deaths} == 1);
}

TEST_CASE("the standings at the end: score down, deaths up, and nothing changes once the match is over")
{
    MatchRules rules = combatRules();
    rules.matchTicks = 400;
    Rig rig(rules);
    rig.put(0, 0.0f, 0.0f);
    rig.put(1, 0.0f, 5.0f);
    rig.put(2, 20.0f, 0.0f);
    rig.give(0, WeaponKind::Stinger, kStingerRounds);
    rig.press(0);
    while (rig.tick() < rules.matchTicks) {
        rig.step();
    }
    const MatchState atEnd = rig.match();
    KartInputs everyone{};
    everyone.fill(kPress); // after the end every input is neutral (D3)
    for (int t = 0; t < 120; ++t) {
        rig.step(everyone);
    }
    CHECK(rig.match() == atEnd);
    CHECK(rig.kart(1).life == LifeState::Wrecked); // no respawn after the end
    const std::vector<StandingRow> rows = standings(rig.match(), rig.sim.state().karts);
    REQUIRE(rows.size() == 3);
    const auto check = [](const StandingRow& r, int seat, int rank, int score, int deaths) {
        CHECK(int{r.seat} == seat);
        CHECK(int{r.rank} == rank);
        CHECK(int{r.score} == score);
        CHECK(int{r.deaths} == deaths);
    };
    check(rows[0], 0, 1, 1, 0);
    check(rows[1], 2, 2, 0, 0);
    check(rows[2], 1, 3, 0, 1);
}
} // TEST_SUITE("sim/combat-scenarios")
