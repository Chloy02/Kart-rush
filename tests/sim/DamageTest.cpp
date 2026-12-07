// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M3 Task 6: phase 5c, applyDamage (ADR-004's two phases). Every entry of a tick is applied at once: a shielded or
// non-live victim is skipped, each victim's amounts are summed, the top attacker (a lethal entry counts as the most)
// is credited and named in lastAttacker, a tie is drawn from the sim's PCG and never decided by seat, and a victim at
// or below 0 HP, or with a lethal entry, is wrecked. The cases call applyDamage directly on hand-built states.
#include "core/FpEnv.hpp"
#include "sim/Events.hpp"
#include "sim/Phases.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Step.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchPhases.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/match/MatchState.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <cstdint>
#include <doctest/doctest.h>
#include <initializer_list>
#include <memory>
#include <set>

using namespace kr::sim;
using kr::core::Vec3;

namespace {

constexpr Tick kNow = 500;

// A hand-built world of live karts on the open floor, 4 m apart, and the context applyDamage reads.
struct Rig {
    explicit Rig(uint64_t seed = 1) : w(emptyWorld(seed))
    {
        rules.combat = true;
        w.tick = kNow;
        for (uint8_t seat = 0; seat < kMaxKarts; ++seat) {
            placeKart(w.karts[seat], handling, {proving::kOpenX - 14.0f + 4.0f * seat, rideHeight(handling), 20.0f},
                      0.0f, 0.0f);
        }
    }
    [[nodiscard]] StepContext ctx() const { return {*world, handling, *sweeper, &rules}; }
    // Applies the entries as one tick's list, under the simulation's MXCSR.
    void apply(std::initializer_list<DamageEntry> entries)
    {
        DamageList list;
        for (const DamageEntry& e : entries) {
            list.push(e);
        }
        const kr::core::ScopedSimFpState fpState;
        applyDamage(rules, ctx(), w, list, events);
    }
    [[nodiscard]] int wrecks() const
    {
        int n = 0;
        for (const SimEvent& e : events.view()) {
            n += e.kind == EventKind::KartWrecked ? 1 : 0;
        }
        return n;
    }

    std::shared_ptr<const PhysicsWorld> world = kr::test::provingGroundsWorld();
    HandlingDef handling;
    std::unique_ptr<ChassisSweeper> sweeper = makeArenaSweeper(*world, handling);
    MatchRules rules;
    WorldState w;
    EventBuffer events;
};

[[nodiscard]] DamageEntry hit(uint8_t victim, uint8_t attacker, uint8_t amount, DamageCause cause = DamageCause::Rocket)
{
    return {victim, attacker, amount, cause, false};
}

[[nodiscard]] DamageEntry lethal(uint8_t victim, uint8_t attacker, DamageCause cause = DamageCause::Ram)
{
    return {victim, attacker, 0, cause, true};
}

[[nodiscard]] SimEvent wreckEvent(uint8_t victim, uint8_t credited, DamageCause cause)
{
    return {kNow, EventKind::KartWrecked, victim, credited, static_cast<uint8_t>(cause), 0};
}

[[nodiscard]] bool hasEvent(const EventBuffer& events, const SimEvent& e)
{
    for (const SimEvent& x : events.view()) {
        if (x == e) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST_SUITE("sim/damage") {
TEST_CASE("a trade (lethal entries A->B and B->A) wrecks both and credits both")
{
    Rig rig;
    rig.apply({lethal(2, 5), lethal(5, 2)});
    for (const uint8_t seat : {2, 5}) {
        INFO("seat " << int{seat});
        CHECK(rig.w.karts[seat].life == LifeState::Wrecked);
        CHECK(rig.w.karts[seat].health == 0);
        CHECK(rig.w.match.seats[seat].score == 1);
        CHECK(rig.w.match.seats[seat].deaths == 1);
    }
    REQUIRE(rig.events.count == 2);
    CHECK(hasEvent(rig.events, wreckEvent(2, 5, DamageCause::Ram)));
    CHECK(hasEvent(rig.events, wreckEvent(5, 2, DamageCause::Ram)));
}

TEST_CASE("45 + 20 from two attackers leaves 35 HP, credited to the 45, whatever the push order or the seats")
{
    Rig rig;
    rig.apply({hit(3, 2, 20), hit(3, 6, 45)});
    CHECK(rig.w.karts[3].health == 35);
    CHECK(rig.w.karts[3].life == LifeState::Driving);
    CHECK(rig.w.karts[3].lastAttacker == 6);
    CHECK(rig.w.karts[3].lastAttackTick == kNow);
    CHECK(rig.events.count == 0);
    CHECK(rig.w.match == MatchState{});

    // An attacker's amounts are summed: 20 + 30 beats a single 45.
    Rig summed;
    summed.apply({hit(3, 6, 45), hit(3, 2, 20), hit(3, 2, 30)});
    CHECK(summed.w.karts[3].health == 5);
    CHECK(summed.w.karts[3].lastAttacker == 2);
}

TEST_CASE("a lethal entry counts as the most damage: it takes the credit from a bigger plain hit")
{
    Rig rig;
    rig.apply({hit(4, 1, 60), lethal(4, 7)});
    CHECK(rig.w.karts[4].life == LifeState::Wrecked);
    CHECK(rig.w.karts[4].lastAttacker == 7);
    CHECK(rig.w.match.seats[7].score == 1);
    CHECK(rig.w.match.seats[1].score == 0);
    REQUIRE(rig.events.count == 1);
    CHECK(rig.events.items[0] == wreckEvent(4, 7, DamageCause::Ram));
}

TEST_CASE("an exact tie is drawn from the sim's PCG: over 64 seeds, each tied attacker wins at least once")
{
    std::set<int> named, credited;
    for (uint64_t seed = 1; seed <= 64; ++seed) {
        // A tie that does not wreck: lastAttacker is the drawn one.
        Rig rig(seed);
        rig.apply({hit(3, 1, 20), hit(3, 6, 20)});
        CHECK(rig.w.karts[3].health == 60);
        named.insert(rig.w.karts[3].lastAttacker);

        // A tie that wrecks: the drawn one is credited, and only it.
        Rig wreck(seed);
        wreck.apply({hit(3, 1, 50), hit(3, 6, 50)});
        REQUIRE(wreck.events.count == 1);
        const uint8_t winner = wreck.events.items[0].seatB;
        CHECK((winner == 1 || winner == 6));
        CHECK(wreck.w.match.seats[winner].score == 1);
        CHECK(wreck.w.match.seats[winner == 1 ? 6 : 1].score == 0);
        CHECK(wreck.w.karts[3].lastAttacker == winner);
        credited.insert(winner);

        // The same seed draws the same winner: the draw is state, not chance.
        Rig again(seed);
        again.apply({hit(3, 1, 50), hit(3, 6, 50)});
        CHECK(again.events.items[0].seatB == winner);
        CHECK(again.w.rngState == wreck.w.rngState);
    }
    CHECK(named == std::set<int>{1, 6});
    CHECK(credited == std::set<int>{1, 6});
}

TEST_CASE("a shielded victim is untouched, and nobody is credited")
{
    Rig rig;
    rig.w.karts[4].invulnTicks = 1;
    const KartState before = rig.w.karts[4];
    rig.apply({lethal(4, 2), hit(4, 6, 45, DamageCause::Mine), hit(4, 1, 0, DamageCause::Ram)});
    CHECK(rig.w.karts[4].life == LifeState::Driving);
    CHECK(rig.w.karts[4].health == before.health);
    CHECK(rig.w.karts[4].lastAttacker == -1);
    CHECK(rig.w.karts[4].lastAttackTick == 0);
    CHECK(rig.events.count == 0);
    CHECK(rig.w.match == MatchState{});
}

TEST_CASE("a victim that is not live is skipped: a wreck is not wrecked again, an empty seat stays empty")
{
    Rig rig;
    rig.w.karts[2].life = LifeState::Wrecked;
    rig.w.karts[2].health = 0;
    rig.w.karts[2].respawnTicks = 90;
    clearKart(rig.w.karts[7]);
    rig.apply({lethal(2, 5), hit(7, 5, 45)});
    CHECK(rig.w.karts[2].respawnTicks == 90);
    CHECK(rig.w.karts[2].lastAttacker == -1);
    CHECK(rig.w.karts[7].active == 0);
    CHECK(rig.w.karts[7].health == 0);
    CHECK(rig.events.count == 0);
    CHECK(rig.w.match == MatchState{});
}

TEST_CASE("no self-damage (D7): an entry from the victim itself is ignored")
{
    Rig rig;
    rig.apply({hit(3, 3, 100), lethal(3, 3)});
    CHECK(rig.w.karts[3].life == LifeState::Driving);
    CHECK(rig.w.karts[3].health == kMaxHealth);
    CHECK(rig.w.karts[3].lastAttacker == -1);
    CHECK(rig.events.count == 0);
}

TEST_CASE("health floors at 0: exactly 100 wrecks, and more than the health left never wraps")
{
    Rig rig;
    rig.w.karts[1].health = 30;
    rig.apply({hit(1, 4, 45), hit(5, 4, 45), hit(5, 6, 45), hit(5, 4, 10)});
    CHECK(rig.w.karts[1].life == LifeState::Wrecked);
    CHECK(rig.w.karts[1].health == 0);
    CHECK(rig.w.karts[5].life == LifeState::Wrecked); // 55 + 45 = 100 exactly
    CHECK(rig.w.karts[5].health == 0);
    CHECK(rig.w.match.seats[4].score == 2);
    CHECK(rig.wrecks() == 2);
}

TEST_CASE("several big hits on one victim are summed without wrapping: 100 + 100 + 56 from one attacker wrecks")
{
    // As bytes, 256 would wrap to 0 and the victim would live: three mines on one kart, or a ram on top of them.
    Rig rig;
    rig.apply({hit(2, 4, 100, DamageCause::Mine), hit(2, 4, 100, DamageCause::Mine), hit(2, 4, 56, DamageCause::Mine)});
    CHECK(rig.w.karts[2].life == LifeState::Wrecked);
    CHECK(rig.w.karts[2].health == 0);
    REQUIRE(rig.events.count == 1);
    CHECK(rig.events.items[0] == wreckEvent(2, 4, DamageCause::Mine));
}

TEST_CASE("a bump-only tick, or a Stinger round of 0, names the attacker and changes no HP")
{
    Rig rig;
    rig.apply({hit(1, 2, 0, DamageCause::Ram), hit(2, 1, 0, DamageCause::Ram), hit(6, 3, 0, DamageCause::Stinger)});
    CHECK(rig.w.karts[1].lastAttacker == 2);
    CHECK(rig.w.karts[2].lastAttacker == 1);
    CHECK(rig.w.karts[6].lastAttacker == 3);
    for (const uint8_t seat : {1, 2, 6}) {
        INFO("seat " << int{seat});
        CHECK(rig.w.karts[seat].lastAttackTick == kNow);
        CHECK(rig.w.karts[seat].health == kMaxHealth);
        CHECK(rig.w.karts[seat].life == LifeState::Driving);
    }
    CHECK(rig.events.count == 0);
    CHECK(rig.w.match == MatchState{});
}

TEST_CASE("a wreck: Wrecked at 0 HP, weapon and motion cleared, the rules' respawn delay, a death, a KartWrecked")
{
    Rig rig;
    rig.rules.respawnTicks = 200;
    KartState& k = rig.w.karts[0];
    k.health = 40;
    k.weapon = static_cast<uint8_t>(WeaponKind::Stinger);
    k.ammo = 50;
    k.weaponCooldown = 2;
    k.velocity = {3.0f, -1.0f, 7.0f};
    k.angularVelocity = {0.5f, 1.0f, -2.0f};
    // The credited attacker's own strongest entry names the cause, not its first one.
    rig.apply({hit(0, 4, 1, DamageCause::Stinger), hit(0, 4, 45, DamageCause::Rocket)});
    CHECK(k.life == LifeState::Wrecked);
    CHECK(k.health == 0);
    CHECK(k.weapon == 0);
    CHECK(k.ammo == 0);
    CHECK(k.weaponCooldown == 0);
    CHECK(k.velocity == Vec3{});
    CHECK(k.angularVelocity == Vec3{});
    CHECK(k.respawnTicks == 200);
    CHECK(k.lastAttacker == 4);
    CHECK(rig.w.match.seats[0].deaths == 1);
    CHECK(rig.w.match.seats[4].score == 1);
    REQUIRE(rig.events.count == 1);
    CHECK(rig.events.items[0] == wreckEvent(0, 4, DamageCause::Rocket));
}

TEST_CASE("score and deaths saturate at 255")
{
    Rig rig;
    rig.w.match.seats[2].score = 255;
    rig.w.match.seats[3].deaths = 255;
    rig.apply({lethal(3, 2)});
    CHECK(rig.w.match.seats[2].score == 255);
    CHECK(rig.w.match.seats[3].deaths == 255);
    CHECK(rig.w.karts[3].life == LifeState::Wrecked);
}
} // TEST_SUITE("sim/damage")
