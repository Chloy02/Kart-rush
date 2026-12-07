// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M3 Task 6: wrecks over time. The spawn a wreck will use is chosen at the wreck tick, once every wreck of the tick is
// applied (D9); a wrecked kart comes back after the rules' respawn delay, shielded; a live kart below the kill height
// is wrecked as Void with the 3 s credit rule (D12); after the end nothing of that runs, but the clean-up does. Most
// cases call applyDamage and stepMatchFlow directly; the respawn's timing runs whole ticks through Simulation.
#include "core/FpEnv.hpp"
#include "sim/Events.hpp"
#include "sim/Phases.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/Step.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchPhases.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/match/MatchState.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/EntityCollision.hpp"
#include "sim/world/PhysicsWorld.hpp"

#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <initializer_list>
#include <memory>

using namespace kr::sim;
using kr::core::Vec3;
using kr::test::KartInputs;

namespace {

constexpr Tick kNow = 1000;
constexpr uint64_t kSeed = 1;

[[nodiscard]] MatchRules combatRules()
{
    MatchRules rules;
    rules.combat = true;
    return rules;
}

// A hand-built world with no karts yet, and the context the phases read. Proving Grounds' spawn i is at
// (kOpenX - 9 + 6 (i % 4), 0, -6 + 12 (i / 4)): two rows of four, 6 m apart, the rows 12 m apart.
struct Rig {
    Rig() : w(emptyWorld(kSeed)) { w.tick = kNow; }
    [[nodiscard]] StepContext ctx() const { return {*world, handling, *sweeper, &rules}; }
    [[nodiscard]] const SpawnPoint& spawn(int i) const { return world->spawns()[static_cast<std::size_t>(i)]; }
    // A live kart at rest, at spawn i's place.
    void onSpawn(uint8_t seat, int i)
    {
        placeKart(w.karts[seat], handling, spawn(i).ground + Vec3{0.0f, rideHeight(handling), 0.0f}, 0.0f, 0.0f);
    }
    void apply(std::initializer_list<DamageEntry> entries)
    {
        DamageList list;
        for (const DamageEntry& e : entries) {
            list.push(e);
        }
        const kr::core::ScopedSimFpState fpState;
        applyDamage(rules, ctx(), w, list, events);
    }
    void flow()
    {
        const kr::core::ScopedSimFpState fpState;
        stepMatchFlow(ctx(), w, events);
    }

    std::shared_ptr<const PhysicsWorld> world = kr::test::provingGroundsWorld();
    HandlingDef handling;
    std::unique_ptr<ChassisSweeper> sweeper = makeArenaSweeper(*world, handling);
    MatchRules rules = combatRules();
    WorldState w;
    EventBuffer events;
};

[[nodiscard]] DamageEntry lethal(uint8_t victim, uint8_t attacker)
{
    return {victim, attacker, 0, DamageCause::Ram, true};
}

// lastAttacker -1 always comes with lastAttackTick 0, in every active kart (review minor 1).
[[nodiscard]] bool attacksCanonical(const WorldState& w)
{
    for (const KartState& k : w.karts) {
        if (k.active != 0 && k.lastAttacker == -1 && k.lastAttackTick != 0) {
            return false;
        }
    }
    return true;
}

} // namespace

TEST_SUITE("sim/match-flow") {
TEST_CASE("a respawn after exactly 180 ticks, at the spawn chosen at the wreck, with full health and 120 shield ticks")
{
    const MatchRules rules = combatRules();
    Simulation sim(kr::test::provingGroundsWorld(), HandlingDef{}, kSeed, rules);
    WorldState& w = sim.state();
    const auto& spawns = sim.physics()->spawns();
    const float ride = rideHeight(sim.handling());
    // Seat 1 sits on spawn 0, so the farthest spawn from it is 7 (not seat 0's own spawn 0); seat 0 falls in the void.
    placeKart(w.karts[1], sim.handling(), spawns[0].ground + Vec3{0.0f, ride, 0.0f}, 0.0f, 0.0f);
    placeKart(w.karts[0], sim.handling(), {-120.0f, -99.0f, 300.0f}, 0.0f, 0.0f);
    w.karts[0].lastAttacker = 1;
    w.karts[0].lastAttackTick = 0; // under 3 s old when the kart falls below the kill height: credited

    EventBuffer events;
    const KartInputs none{};
    Tick wreckTick = 0;
    float wreckY = 0.0f;
    for (int t = 0; t < 600 && wreckTick == 0; ++t) {
        events.clear();
        const Tick tick = w.tick;
        sim.step(none, events);
        if (w.karts[0].life == LifeState::Wrecked) {
            wreckTick = tick;
            wreckY = w.karts[0].position.y;
        }
    }
    REQUIRE(wreckTick > 0);
    CHECK(wreckY < kEntityKillHeight);
    REQUIRE(events.count == 1);
    CHECK(events.items[0] ==
          SimEvent{wreckTick, EventKind::KartWrecked, 0, 1, static_cast<uint8_t>(DamageCause::Void), 0});
    CHECK(w.match.seats[0].respawnPoint == 7);
    CHECK(w.match.seats[0].deaths == 1);
    CHECK(w.match.seats[1].score == 1);

    // Wrecked in the states after ticks wreckTick .. wreckTick + 178, where it stays put; driving in the state after
    // tick wreckTick + 179: the state of tick wreckTick + 180.
    bool canonical = true;
    while (w.tick < wreckTick + 180) {
        CHECK(w.karts[0].life == LifeState::Wrecked);
        CHECK(w.karts[0].position.y == wreckY);
        events.clear();
        sim.step(none, events);
        CHECK(events.count == 0); // a respawn emits nothing (D10)
        canonical = canonical && attacksCanonical(w);
    }
    CHECK(canonical);
    const KartState& k = w.karts[0];
    REQUIRE(k.life == LifeState::Driving);
    CHECK(k.health == kMaxHealth);
    CHECK(k.invulnTicks == 120);
    CHECK(k.position.x == spawns[7].ground.x);
    CHECK(k.position.z == spawns[7].ground.z);
    CHECK(k.velocity == Vec3{});
    CHECK(k.lastAttacker == -1);
    CHECK(k.lastAttackTick == 0);
    CHECK(k.respawnTicks == 0);
}

TEST_CASE("a wrecked kart counts down and comes back at its stored spawn, with the rules' shield")
{
    Rig rig;
    rig.rules.shieldTicks = 77;
    rig.onSpawn(2, 0);
    KartState& k = rig.w.karts[2];
    k.life = LifeState::Wrecked;
    k.health = 0;
    k.respawnTicks = 2;
    rig.w.match.seats[2].respawnPoint = 4; // chosen at the wreck; seat 5 nearby now does not change it
    rig.onSpawn(5, 4);

    rig.flow();
    CHECK(k.life == LifeState::Wrecked);
    CHECK(k.respawnTicks == 1);
    rig.flow();
    REQUIRE(k.life == LifeState::Driving);
    CHECK(k.health == kMaxHealth);
    CHECK(k.invulnTicks == 77);
    CHECK(k.position.x == rig.spawn(4).ground.x);
    CHECK(k.position.z == rig.spawn(4).ground.z);
    CHECK(rig.events.count == 0);
}

TEST_CASE("the chosen spawn is the one whose nearest live enemy is farthest away; ties go to the lower index (D9)")
{
    // One live enemy on spawn 0: spawn 7 is the farthest.
    Rig one;
    one.onSpawn(0, 0);
    one.onSpawn(3, 5);
    one.apply({lethal(3, 0)});
    CHECK(one.w.match.seats[3].respawnPoint == 7);

    // Live enemies on spawns 0 and 7: spawns 2, 3, 4 and 5 all have their nearest at 12 m, so 2 is chosen (a sum of
    // distances would choose 3). A wrecked kart and an empty seat count for nothing, even on spawn 2 itself.
    Rig two;
    two.onSpawn(0, 0);
    two.onSpawn(7, 7);
    two.onSpawn(3, 6);
    two.onSpawn(5, 2);
    two.w.karts[5].life = LifeState::Wrecked;
    two.w.karts[5].respawnTicks = 100;
    two.apply({lethal(3, 0)});
    CHECK(two.w.match.seats[3].respawnPoint == 2);
}

TEST_CASE("in a trade, the spawns are chosen once both wrecks are in: swapping the karts' seats changes nothing")
{
    // A and B trade; C lives on spawn 0. B sits on spawn 7 and A on spawn 3: if either still counted as live for the
    // other, that kart would avoid the other's spawn.
    for (const bool swapped : {false, true}) {
        INFO("swapped " << swapped);
        Rig rig;
        const uint8_t a = swapped ? 2 : 1, b = swapped ? 1 : 2;
        rig.onSpawn(a, 3);
        rig.onSpawn(b, 7);
        rig.onSpawn(6, 0);
        rig.apply({lethal(a, b), lethal(b, a)});
        REQUIRE(rig.w.karts[a].life == LifeState::Wrecked);
        REQUIRE(rig.w.karts[b].life == LifeState::Wrecked);
        CHECK(rig.w.match.seats[a].respawnPoint == 7);
        CHECK(rig.w.match.seats[b].respawnPoint == 7);
    }
}

TEST_CASE("a void death (D12): an attacker within 3 s scores; with none, the victim loses 1, never below 0")
{
    const auto fall = [](Rig& rig, uint8_t seat) {
        rig.w.karts[seat].position.y = kEntityKillHeight - 0.5f;
        rig.w.karts[seat].velocity = {0.0f, -20.0f, 0.0f};
    };
    Rig rig;
    rig.onSpawn(4, 0);
    for (const uint8_t seat : {0, 1, 2, 3, 5}) {
        rig.onSpawn(seat, seat + 1);
        fall(rig, seat);
    }
    rig.w.karts[0].lastAttacker = 4; // 2 s ago
    rig.w.karts[0].lastAttackTick = kNow - 120;
    rig.w.karts[1].lastAttacker = 4; // 3 s ago exactly: still credited
    rig.w.karts[1].lastAttackTick = kNow - 180;
    rig.w.karts[2].lastAttacker = 4; // 4 s ago: no credit
    rig.w.karts[2].lastAttackTick = kNow - 240;
    rig.w.match.seats[2].score = 2;
    rig.w.karts[3].invulnTicks = 50; // a shield does not beat the void
    rig.w.match.seats[5].score = 0;
    rig.flow();

    for (const uint8_t seat : {0, 1, 2, 3, 5}) {
        INFO("seat " << int{seat});
        CHECK(rig.w.karts[seat].life == LifeState::Wrecked);
        CHECK(rig.w.karts[seat].velocity == Vec3{});
        CHECK(rig.w.karts[seat].position.y == kEntityKillHeight - 0.5f);
        CHECK(rig.w.match.seats[seat].deaths == 1);
        CHECK(rig.w.match.seats[seat].respawnPoint == 7); // the farthest from seat 4, the one live kart
    }
    CHECK(rig.w.match.seats[4].score == 2);
    CHECK(rig.w.match.seats[2].score == 1);
    CHECK(rig.w.match.seats[3].score == 0);
    CHECK(rig.w.match.seats[5].score == 0);
    CHECK(rig.w.karts[4].life == LifeState::Driving);
    REQUIRE(rig.events.count == 5);
    const auto voidWreck = [](uint8_t victim, uint8_t credited) {
        return SimEvent{kNow, EventKind::KartWrecked, victim, credited, static_cast<uint8_t>(DamageCause::Void), 0};
    };
    rig.events.sortCanonical();
    CHECK(rig.events.items[0] == voidWreck(0, 4));
    CHECK(rig.events.items[1] == voidWreck(1, 4));
    CHECK(rig.events.items[2] == voidWreck(2, kNoSeat));
    CHECK(rig.events.items[3] == voidWreck(3, kNoSeat));
    CHECK(rig.events.items[4] == voidWreck(5, kNoSeat));
    CHECK(attacksCanonical(rig.w));
}

TEST_CASE("after matchOver: no respawn, no void death and no damage, but an attack 181 ticks old is still cleared")
{
    Rig rig;
    rig.rules.matchTicks = kNow;
    rig.onSpawn(0, 0);
    rig.onSpawn(1, 1);
    rig.onSpawn(2, 2);
    rig.onSpawn(3, 3);
    KartState& wreck = rig.w.karts[0];
    wreck.life = LifeState::Wrecked;
    wreck.respawnTicks = 1;
    rig.w.karts[1].lastAttacker = 2;
    rig.w.karts[1].lastAttackTick = kNow - 181;
    // A kart that falls after the end is put back on its seat's spawn, so that it never leaves the wire's position
    // range while the results show: no wreck, no score, no event.
    KartState& fallen = rig.w.karts[3];
    fallen.position = {-120.0f, kEntityKillHeight - 0.5f, 300.0f};
    fallen.lastAttacker = 2;
    fallen.lastAttackTick = kNow - 10;

    rig.flow();
    rig.apply({lethal(2, 1), {1, 2, 45, DamageCause::Rocket, false}});
    CHECK(wreck.life == LifeState::Wrecked);
    CHECK(wreck.respawnTicks == 1);
    CHECK(rig.w.karts[1].lastAttacker == -1);
    CHECK(rig.w.karts[1].lastAttackTick == 0);
    CHECK(rig.w.karts[1].health == kMaxHealth);
    CHECK(rig.w.karts[2].life == LifeState::Driving);
    CHECK(fallen.life == LifeState::Driving);
    CHECK(fallen.position.x == rig.spawn(3).ground.x);
    CHECK(fallen.position.y > kEntityKillHeight);
    CHECK(fallen.position.z == rig.spawn(3).ground.z);
    CHECK(rig.events.count == 0);
    CHECK(rig.w.match == MatchState{});
    CHECK(attacksCanonical(rig.w));
}
} // TEST_SUITE("sim/match-flow")
