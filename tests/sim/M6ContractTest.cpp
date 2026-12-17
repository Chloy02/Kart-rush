// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M6 Task 1: the sim's contracts that M6's waves build on. The arena registry and validateArena; hazardAt, fellOut and
// the step's fallen-kart hooks; the four new weapons' and entity kinds' tables; fireWeapons' bookkeeping for them;
// handlingFor; Overdrive's immunity in applyDamage (review I1); v1MatchRules; and the HUD's and the kill feed's text
// for the new values (review B1). The goldens stay in their own files (DeterminismTest, CombatDeterminismTest,
// PhysicsWorldTest).
#include "core/FpEnv.hpp"
#include "core/Vec3.hpp"
#include "game/app/MatchFeed.hpp"
#include "game/ui/HudLayout.hpp"
#include "net/client/EventLedger.hpp"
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
#include "sim/match/Weapons.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/ArenaFeatures.hpp"
#include "sim/world/Arenas.hpp"
#include "sim/world/EntityCollision.hpp"
#include "sim/world/EntityState.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <memory>
#include <numeric>
#include <span>
#include <string>
#include <utility>

using namespace kr::sim;
using kr::core::Vec3;
using kr::test::KartInputs;

namespace {

constexpr InputCmd kPress{0, 0, kFireHeld | kFirePressed, 0};
constexpr InputCmd kHeld{0, 0, kFireHeld, 0};

[[nodiscard]] constexpr InputCmd release(uint8_t charge)
{
    return {0, 0, kFireReleased, charge};
}

[[nodiscard]] MatchRules combatRules()
{
    MatchRules rules;
    rules.combat = true;
    return rules;
}

[[nodiscard]] bool mentions(const std::string& problem, const char* what)
{
    return problem.find(what) != std::string::npos;
}

// One kart, seat 0, at rest on the proving grounds' open floor, with combat on (MatchStateTest's rig).
struct Rig {
    Rig() : sim(kr::test::provingGroundsWorld(), HandlingDef{}, 1, combatRules())
    {
        placeKart(kart(), sim.handling(), {proving::kOpenX, rideHeight(sim.handling()), 0.0f}, 0.0f, 0.0f);
    }
    KartState& kart() { return sim.state().karts[0]; }
    void give(WeaponKind kind)
    {
        kart().weapon = static_cast<uint8_t>(kind);
        kart().ammo = weaponDef(kind).ammo;
        kart().weaponCooldown = 0;
    }
    void step(InputCmd c = {})
    {
        KartInputs inputs{};
        inputs[0] = c;
        events.clear();
        sim.step(inputs, events);
    }

    Simulation sim;
    EventBuffer events;
};

// The stub arena with a teleporter pair that validateArena accepts: boxes in two far corners, clear of every spawn and
// loot point, each exit on the floor outside both boxes.
[[nodiscard]] ArenaDef withTeleporters()
{
    ArenaDef a = lavaIsle();
    a.features.teleporters.push_back({{-50.0f, 0.0f, -50.0f}, {-46.0f, 3.0f, -46.0f}, {20.0f, 0.0f, -20.0f}, 0.0f});
    a.features.teleporters.push_back({{46.0f, 0.0f, 46.0f}, {50.0f, 3.0f, 50.0f}, {-20.0f, 0.0f, 20.0f}, 0.0f});
    return a;
}

} // namespace

TEST_SUITE("sim/m6-contract") {
TEST_CASE("the arena registry: every id round-trips through its kebab name, which is its ArenaDef's name")
{
    CHECK(kArenaCount == 4); // re-pin, v1.2: Lock Yard is id 3
    CHECK(arenaName(ArenaId::ProvingGrounds) == "proving-grounds");
    CHECK(arenaName(ArenaId::LavaIsle) == "lava-isle");
    CHECK(arenaName(ArenaId::SkyDocks) == "sky-docks");
    CHECK(arenaTitle(ArenaId::ProvingGrounds) == "Proving Grounds");
    CHECK(arenaTitle(ArenaId::LavaIsle) == "Lava Isle");
    CHECK(arenaTitle(ArenaId::SkyDocks) == "Sky Docks");
    CHECK(arenaName(ArenaId::LockYard) == "lock-yard");
    CHECK(arenaTitle(ArenaId::LockYard) == "Lock Yard");
    for (int i = 0; i < kArenaCount; ++i) {
        const auto id = static_cast<ArenaId>(i);
        CAPTURE(i);
        CHECK(parseArenaName(arenaName(id)) == id);
        CHECK(arenaDef(id).name == arenaName(id));
    }
    for (const char* bad : {"lava_isle", "Lava Isle", "LAVA-ISLE", "", "lava-isle "}) {
        CAPTURE(bad);
        CHECK_FALSE(parseArenaName(bad).has_value());
    }
    CHECK(arenaName(static_cast<ArenaId>(4)).empty()); // a value no arena has (re-pin, v1.2: Lock Yard is 3)
    CHECK(arenaTitle(static_cast<ArenaId>(4)).empty());
}

TEST_CASE("validateArena passes the proving grounds and both stubs, and names the first problem otherwise")
{
    const HandlingDef h;
    CHECK(validateArena(provingGrounds(), h).empty());
    CHECK(validateArena(lavaIsle(), h).empty());
    CHECK(validateArena(skyDocks(), h).empty());
    CHECK(validateArena(withTeleporters(), h).empty());

    ArenaDef hazard = lavaIsle(); // a loot point inside a hazard
    hazard.features.hazards.push_back({hazard.lootPoints[4] - Vec3{1.0f, 1.0f, 1.0f},
                                       hazard.lootPoints[4] + Vec3{1.0f, 2.0f, 1.0f}, HazardKind::Lava});
    CHECK(mentions(validateArena(hazard, h), "loot point 4"));

    ArenaDef overNothing = lavaIsle(); // a spawn over nothing
    overNothing.spawns[3].ground = {500.0f, 0.0f, 500.0f};
    CHECK(mentions(validateArena(overNothing, h), "spawn 3"));

    ArenaDef exitInBox = withTeleporters(); // the first exit inside the second box
    exitInBox.features.teleporters[0].exitGround = {48.0f, 0.0f, 48.0f};
    CHECK(mentions(validateArena(exitInBox, h), "teleporter 0"));

    ArenaDef exitOverVoid = withTeleporters(); // the second exit over nothing
    exitOverVoid.features.teleporters[1].exitGround = {500.0f, 0.0f, 500.0f};
    CHECK(mentions(validateArena(exitOverVoid, h), "teleporter 1"));

    ArenaDef seventeen = lavaIsle(); // 17 loot points
    while (seventeen.lootPoints.size() < 17) {
        seventeen.lootPoints.push_back(seventeen.lootPoints[4]);
    }
    CHECK(mentions(validateArena(seventeen, h), "17 loot points"));

    ArenaDef nearSpawn = lavaIsle(); // a loot point under 3 m from a spawn
    nearSpawn.lootPoints[0] = nearSpawn.spawns[5].ground + Vec3{2.0f, 0.0f, 0.0f};
    CHECK(mentions(validateArena(nearSpawn, h), "loot point 0"));

    ArenaDef farProp = lavaIsle(); // a prop outside the arena's bounds
    farProp.props.push_back({PropKind::Rock, {0.0f, 0.0f, 10.0f}});
    farProp.props.push_back({PropKind::Lamp, {500.0f, 0.0f, 0.0f}});
    // the far Lamp is the last prop; the real arena has its own props before it
    const std::string farName = "prop " + std::to_string(farProp.props.size() - 1);
    CHECK(mentions(validateArena(farProp, h), farName.c_str()));
}

TEST_CASE("hazardAt: each box's min is inside and its max is not; fellOut: below the kill height, or in a hazard")
{
    ArenaFeatures f;
    f.hazards.push_back({{0.0f, 0.0f, 0.0f}, {2.0f, 2.0f, 2.0f}, HazardKind::Lava});
    f.hazards.push_back({{2.0f, 0.0f, 0.0f}, {4.0f, 2.0f, 2.0f}, HazardKind::Void});
    CHECK(hazardAt(f, {0.0f, 0.0f, 0.0f}) == &f.hazards[0]);
    CHECK(hazardAt(f, {1.0f, 1.0f, 1.0f}) == &f.hazards[0]);
    CHECK(hazardAt(f, {2.0f, 1.0f, 1.0f}) == &f.hazards[1]); // the shared face is the second box's min
    CHECK(hazardAt(f, {4.0f, 1.0f, 1.0f}) == nullptr);
    CHECK(hazardAt(f, {1.0f, 2.0f, 1.0f}) == nullptr);
    CHECK(hazardAt(f, {1.0f, 1.0f, 2.0f}) == nullptr);
    CHECK(hazardAt(f, {1.0f, -0.001f, 1.0f}) == nullptr);
    CHECK(hazardAt(ArenaFeatures{}, {1.0f, 1.0f, 1.0f}) == nullptr);

    KartState k{};
    k.position = {0.0f, -100.01f, 0.0f};
    CHECK(fellOut(ArenaFeatures{}, k));
    k.position = {0.0f, kEntityKillHeight, 0.0f}; // a strict <
    CHECK_FALSE(fellOut(ArenaFeatures{}, k));
    k.position = {1.0f, 1.0f, 1.0f};
    CHECK(fellOut(f, k));
    CHECK_FALSE(fellOut(ArenaFeatures{}, k));
}

TEST_CASE("the step's fallen-kart rules use fellOut: lava re-places a kart with combat off, and wrecks it (Void) with "
          "combat on")
{
    ArenaDef arena = lavaIsle();
    arena.features.hazards.push_back({{20.0f, -1.0f, 20.0f}, {30.0f, 3.0f, 30.0f}, HazardKind::Lava});
    const auto world = std::make_shared<const PhysicsWorld>(arena, HandlingDef{});
    REQUIRE(world->features().hazards.size() == arena.features.hazards.size()); // copied at construction
    CHECK(world->features().hazards[0].kind == HazardKind::Lava);

    for (const bool combat : {false, true}) {
        CAPTURE(combat);
        MatchRules rules;
        rules.combat = combat;
        Simulation sim(world, HandlingDef{}, 1, rules);
        placeKart(sim.state().karts[0], sim.handling(), {25.0f, rideHeight(sim.handling()), 25.0f}, 0.0f, 0.0f);
        KartInputs inputs{};
        EventBuffer events;
        sim.step(inputs, events);
        const KartState& k = sim.state().karts[0];
        if (!combat) {
            const Vec3 spawn = arena.spawns[0].ground + Vec3{0.0f, rideHeight(sim.handling()), 0.0f};
            CHECK(kr::core::lengthSq(k.position - spawn) < 1e-6f);
            CHECK(k.life == LifeState::Driving);
            CHECK(events.count == 0);
        } else {
            CHECK(k.life == LifeState::Wrecked);
            REQUIRE(events.count == 1);
            CHECK(events.items[0].kind == EventKind::KartWrecked);
            CHECK(events.items[0].reserved == static_cast<uint8_t>(DamageCause::Void));
            CHECK(events.items[0].seatB == kNoSeat);
        }
    }
}

TEST_CASE("the weapons table: the four new rows exactly, and boomerRange from 8 m to 30 m by charge")
{
    CHECK(kWeaponKinds == 9);
    CHECK(static_cast<int>(WeaponKind::Boomer) == 5);
    CHECK(static_cast<int>(WeaponKind::FrostBlaster) == 6);
    CHECK(static_cast<int>(WeaponKind::Overdrive) == 7);
    CHECK(static_cast<int>(WeaponKind::Sentry) == 8);
    CHECK(weaponDef(WeaponKind::Boomer) == WeaponDef{.ammo = 4,
                                                     .cooldownTicks = 30,
                                                     .windupTicks = 6,
                                                     .flightTicks = 240,
                                                     .damage = 100,
                                                     .splashDamage = 45,
                                                     .splashRadius = 4.0f,
                                                     .range = 30.0f,
                                                     .minRange = 8.0f,
                                                     .fullChargeTicks = 60});
    CHECK(weaponDef(WeaponKind::FrostBlaster) == WeaponDef{.ammo = 3,
                                                           .cooldownTicks = 15,
                                                           .windupTicks = 6,
                                                           .flightTicks = 120,
                                                           .speed = 45.0f,
                                                           .damage = 10,
                                                           .freezeTicks = 150});
    CHECK(weaponDef(WeaponKind::Overdrive) ==
          WeaponDef{.ammo = 1, .cooldownTicks = 300, .speedScale = 1.45f, .steerScale = 1.0f});
    CHECK(weaponDef(WeaponKind::Sentry) ==
          WeaponDef{.ammo = 1, .cooldownTicks = 15, .flightTicks = 600, .damage = 2, .range = 25.0f, .roundTicks = 10});
    CHECK(weaponDef(static_cast<WeaponKind>(9)) == WeaponDef{}); // past the table: all-zero

    CHECK(boomerRange(0) == 8.0f);
    CHECK(boomerRange(30) == 19.0f);
    CHECK(boomerRange(60) == 30.0f);
    CHECK(boomerRange(61) == 30.0f);
    CHECK(boomerRange(255) == 30.0f);
}

TEST_CASE("the entity kinds, the damage causes and the v1 rules")
{
    CHECK(static_cast<int>(EntityKind::Shell) == 7);
    CHECK(static_cast<int>(EntityKind::FrostShot) == 8);
    CHECK(static_cast<int>(EntityKind::Sentry) == 9);
    CHECK(kindDef(EntityKind::Shell) == EntityKindDef{EntityClass::Projectile, 0.30f, 1.0f, 246, false, true});
    CHECK(kindDef(EntityKind::FrostShot) == EntityKindDef{EntityClass::Projectile, 0.25f, 0.0f, 126, false, true});
    CHECK(kindDef(EntityKind::Sentry) == EntityKindDef{EntityClass::Deployable, 0.50f, 1.0f, 600, false, true});
    CHECK(kindDef(static_cast<EntityKind>(10)).lifetimeTicks == 0); // past the table: all-zero

    CHECK(static_cast<int>(DamageCause::Shell) == 6);
    CHECK(static_cast<int>(DamageCause::Frost) == 7);
    CHECK(static_cast<int>(DamageCause::Sentry) == 8);
    CHECK(static_cast<int>(DamageCause::Shatter) == 9);

    // MatchRules{} keeps M3's table, the goldens' rules (D7); the v1 table is opt-in (D16).
    const MatchRules m3;
    CHECK(m3.lootWeights == std::array<uint8_t, kWeaponKinds>{0, 25, 35, 25, 15, 0, 0, 0, 0});
    CHECK_FALSE(m3.combat);
    CHECK(kV1LootWeights == std::array<uint8_t, kWeaponKinds>{0, 14, 18, 14, 10, 12, 12, 8, 12});
    CHECK(std::accumulate(kV1LootWeights.begin(), kV1LootWeights.end(), 0) == 100);
    const MatchRules v1 = v1MatchRules();
    CHECK(v1.combat);
    CHECK(v1.lootWeights == kV1LootWeights);
    CHECK(v1.matchTicks == 180u * kTickHz);
    CHECK(v1MatchRules(120).matchTicks == 120u * kTickHz);
    CHECK(v1.respawnTicks == m3.respawnTicks); // everything else is MatchRules{}'s
    CHECK(v1.shieldTicks == m3.shieldTicks);
    CHECK(v1.attackCreditTicks == m3.attackCreditTicks);
    CHECK(v1.lootRespawnTicks == m3.lootRespawnTicks);
    CHECK(v1.lootPickupRadius == m3.lootPickupRadius);
}

TEST_CASE("fireWeapons: a frozen kart neither fires nor runs its Stinger (D13)")
{
    Rig rockets;
    rockets.give(WeaponKind::TriRockets);
    rockets.kart().freezeTicks = 150;
    rockets.step(kPress);
    CHECK(rockets.kart().ammo == 3);
    CHECK(rockets.kart().weaponCooldown == 0);
    CHECK(rockets.sim.state().entityCount == 0);

    Rig stinger; // a running Stinger pauses
    stinger.give(WeaponKind::Stinger);
    stinger.kart().ammo = 100;
    stinger.kart().freezeTicks = 2;
    stinger.step();
    CHECK(stinger.kart().ammo == 100);
    stinger.step(); // the freeze runs out in this tick's timers, after the fire phase
    CHECK(stinger.kart().ammo == 100);
    stinger.step();
    CHECK(stinger.kart().ammo == 99);
}

TEST_CASE("fireWeapons: the Boomer fires on a release with charge >= 1; the Frost Blaster and the Sentry on a press")
{
    Rig boomer;
    boomer.give(WeaponKind::Boomer);
    boomer.step(kPress); // a press alone does nothing
    boomer.step(kHeld);
    CHECK(boomer.kart().ammo == 4);
    CHECK(boomer.kart().weaponCooldown == 0);
    boomer.step(release(20));
    CHECK(boomer.kart().ammo == 3);
    CHECK(boomer.kart().weaponCooldown == 29); // 30, counted once by the release tick's own timers
    for (int t = 0; t < 29; ++t) {
        boomer.step();
    }
    REQUIRE(boomer.kart().weaponCooldown == 0);
    boomer.step(release(0)); // no charge: nothing
    CHECK(boomer.kart().ammo == 3);
    CHECK(boomer.kart().weaponCooldown == 0);

    for (const WeaponKind kind : {WeaponKind::FrostBlaster, WeaponKind::Sentry}) {
        CAPTURE(static_cast<int>(kind));
        Rig rig;
        rig.give(kind);
        rig.step(release(20)); // a release alone does nothing
        CHECK(rig.kart().ammo == weaponDef(kind).ammo);
        rig.step(kPress);
        CHECK(rig.kart().ammo == weaponDef(kind).ammo - 1);
        CHECK(rig.kart().weaponCooldown == 14);
    }
}

TEST_CASE("fireWeapons: Overdrive's press gives ammo 0 and cooldown 300; active for 300 ticks; then clears")
{
    Rig rig;
    rig.give(WeaponKind::Overdrive);
    CHECK_FALSE(overdriveActive(rig.kart()));
    int activeStates = 0;
    std::array<bool, 305> active{};
    for (std::size_t t = 0; t < active.size(); ++t) {
        rig.step(t == 0 ? kPress : InputCmd{});
        active[t] = overdriveActive(rig.kart());
        activeStates += active[t] ? 1 : 0;
        if (t == 0) {
            CHECK(rig.kart().ammo == 0);
            CHECK(rig.kart().weaponCooldown == 299);
        }
        if (t == 300) {
            CHECK(rig.kart().weapon == 0);
        }
    }
    // On from the press tick (0) through tick 299: the states after ticks 0 to 298, and the press tick itself.
    CHECK(activeStates == 299);
    CHECK(active[298]);
    CHECK_FALSE(active[299]);
}

TEST_CASE("handlingFor picks the Spike Ring's, Overdrive's or the plain handling")
{
    const kr::core::ScopedSimFpState fpState;
    const HandlingDef h;
    KartState k{};
    k.active = 1;
    const auto same = [](const HandlingDef& a, const HandlingDef& b) { return std::memcmp(&a, &b, sizeof a) == 0; };

    CHECK(same(handlingFor(k, h), h));
    k.weapon = static_cast<uint8_t>(WeaponKind::SpikeRing);
    k.ammo = 0;
    k.weaponCooldown = 100;
    CHECK(same(handlingFor(k, h), spikedHandling(h)));
    k.weapon = static_cast<uint8_t>(WeaponKind::Overdrive);
    const HandlingDef od = overdriveHandling(h);
    CHECK(same(handlingFor(k, h), od));
    CHECK(od.topSpeed == h.topSpeed * 1.45f);
    CHECK(od.boostTopSpeed == h.boostTopSpeed * 1.45f);
    HandlingDef rest = od; // nothing else changes, the steering included
    rest.topSpeed = h.topSpeed;
    rest.boostTopSpeed = h.boostTopSpeed;
    CHECK(same(rest, h));
    k.ammo = 1; // held, not pressed
    k.weaponCooldown = 0;
    CHECK(same(handlingFor(k, h), h));
}

TEST_CASE("Overdrive's immunity: a rocket or a lethal ram on a kart in Overdrive does nothing and credits nobody (I1)")
{
    const std::shared_ptr<const PhysicsWorld> world = kr::test::provingGroundsWorld();
    const HandlingDef h;
    const std::unique_ptr<ChassisSweeper> sweeper = makeArenaSweeper(*world, h);
    const MatchRules rules = combatRules();
    for (const bool overdrive : {true, false}) {
        CAPTURE(overdrive);
        WorldState w = emptyWorld(1);
        w.tick = 500;
        for (uint8_t seat = 0; seat < 2; ++seat) {
            placeKart(w.karts[seat], h, {proving::kOpenX + 4.0f * seat, rideHeight(h), 20.0f}, 0.0f, 0.0f);
        }
        KartState& victim = w.karts[1];
        victim.weapon = static_cast<uint8_t>(WeaponKind::Overdrive);
        victim.ammo = overdrive ? 0 : 1;
        victim.weaponCooldown = overdrive ? 200 : 0;
        DamageList damage;
        damage.push({1, 0, 45, DamageCause::Rocket, false});
        damage.push({1, 0, kMaxHealth, DamageCause::Ram, true});
        EventBuffer events;
        {
            const kr::core::ScopedSimFpState fpState;
            applyDamage(rules, StepContext{*world, h, *sweeper, &rules}, w, damage, events);
        }
        if (overdrive) {
            CHECK(victim.life == LifeState::Driving);
            CHECK(victim.health == kMaxHealth);
            CHECK(victim.lastAttacker == -1);
            CHECK(events.count == 0);
            CHECK(w.match.seats[0].score == 0);
        } else { // the control: the same entries wreck it
            CHECK(victim.life == LifeState::Wrecked);
            CHECK(w.match.seats[0].score == 1);
        }
    }
}

TEST_CASE("the HUD and the kill feed name every new weapon and cause (review B1)")
{
    using kr::game::weaponText;
    CHECK(weaponText(WeaponKind::Boomer, 4, 0) == "BOOMER · 4");
    CHECK(weaponText(WeaponKind::FrostBlaster, 3, 0) == "FROST BLASTER · 3");
    CHECK(weaponText(WeaponKind::Overdrive, 1, 0) == "OVERDRIVE");
    CHECK(weaponText(WeaponKind::Sentry, 1, 0) == "SENTRY");

    const std::string dot = " \xC2\xB7 "; // " · " in UTF-8
    for (const auto& [cause, name] :
         {std::pair{DamageCause::Shell, "BOOMER"}, std::pair{DamageCause::Frost, "FROST"},
          std::pair{DamageCause::Sentry, "SENTRY"}, std::pair{DamageCause::Shatter, "SHATTER"}}) {
        CAPTURE(name);
        kr::game::MatchFeed feed;
        kr::net::EventLedger ledger;
        const SimEvent e{.tick = 99,
                         .kind = EventKind::KartWrecked,
                         .seatA = 3,
                         .seatB = 0,
                         .reserved = static_cast<uint8_t>(cause),
                         .entity = 0};
        ledger.onConfirmed(std::span(&e, 1));
        WorldState w = emptyWorld(1);
        w.tick = 100;
        feed.update(w.tick, ledger.actions(), w, 0, 1.0f / 60.0f);
        REQUIRE(feed.killFeed().size() == 1);
        CHECK(feed.killFeed()[0].text == "YOU" + dot + name + dot + "KART 4");
    }
}
} // TEST_SUITE("sim/m6-contract")
