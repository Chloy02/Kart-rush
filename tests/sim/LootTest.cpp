// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M3 Task 7: loot boxes (D11 and the rules table). The cases call stepLoot directly, under the simulation's MXCSR, on
// hand-built worlds, as wave A's sim tasks test their own phases; the last one runs the whole combat tick twice.
#include "core/FpEnv.hpp"
#include "core/Rng.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/Phases.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/StateCodec.hpp"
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

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <memory>
#include <vector>

using namespace kr::sim;
using kr::core::Rng;
using kr::core::Vec3;
using kr::test::KartInputs;
using kr::test::provingGroundsWorld;

namespace {

constexpr uint32_t kWeightSum = 100; // MatchRules{}.lootWeights' sum: the weapon roll is nextBelow(100)
constexpr InputCmd kPress{0, 0, kFireHeld | kFirePressed, 0};

[[nodiscard]] uint8_t weaponId(WeaponKind k)
{
    return static_cast<uint8_t>(k);
}

// stepLoot reads the arena's loot points and the rules; the sweeper is only there because a StepContext needs one.
struct Rig {
    Rig() : world(provingGroundsWorld()), sweeper(makeArenaSweeper(*world, h)) {}

    [[nodiscard]] Vec3 point(int box) const { return world->lootPoints()[static_cast<std::size_t>(box)]; }
    // A live kart in `seat` whose chassis centre is at `at`, at rest, holding nothing.
    void park(WorldState& w, int seat, Vec3 at) const
    {
        placeKart(w.karts[static_cast<std::size_t>(seat)], h, at, 0.0f, 0.0f);
    }
    // One stepLoot at w.tick, as the step's phase 6 calls it; the caller advances the tick.
    [[nodiscard]] std::vector<SimEvent> loot(WorldState& w, const MatchRules* rules = nullptr) const
    {
        const kr::core::ScopedSimFpState fpState;
        EventBuffer events;
        stepLoot(StepContext{*world, h, *sweeper, rules}, w, events);
        CHECK(events.dropped == 0);
        return {events.view().begin(), events.view().end()};
    }

    std::shared_ptr<const PhysicsWorld> world;
    HandlingDef h;
    std::unique_ptr<ChassisSweeper> sweeper;
};

[[nodiscard]] MatchRules combatRules(uint32_t matchTicks = 180 * kTickHz)
{
    MatchRules rules;
    rules.combat = true;
    rules.matchTicks = matchTicks;
    return rules;
}

[[nodiscard]] Vec3 unit(Vec3 v)
{
    const float length = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    return {v.x / length, v.y / length, v.z / length};
}

} // namespace

TEST_SUITE("sim/loot") {
TEST_CASE("Proving Grounds has 12 boxes, and the default weights sum to 100")
{
    const Rig rig;
    REQUIRE(rig.world->lootPoints().size() == 12);
    uint32_t sum = 0;
    for (const uint8_t weight : MatchRules{}.lootWeights) {
        sum += weight;
    }
    CHECK(sum == kWeightSum);
}

TEST_CASE("pickup within 1.8 m of the box's point, from the chassis centre in 3D: at 1.79 m, but not at 1.81 m")
{
    const Rig rig;
    // Across, straight above (a kart flying over a box), and along a diagonal: the distance is the 3D one.
    for (const Vec3 direction : {Vec3{1, 0, 0}, Vec3{0, 0, -1}, Vec3{0, 1, 0}, unit(Vec3{1, 1, -1})}) {
        for (const float distance : {1.79f, 1.81f}) {
            INFO("direction " << direction.x << " " << direction.y << " " << direction.z << ", " << distance << " m");
            WorldState w = emptyWorld(1);
            rig.park(w, 3, rig.point(5) + direction * distance);
            const std::vector<SimEvent> events = rig.loot(w);
            const bool picked = distance < 1.8f;
            CHECK((w.karts[3].weapon != weaponId(WeaponKind::None)) == picked);
            CHECK(events.size() == (picked ? 1u : 0u));
            CHECK((w.match.lootReadyTick[5] != 0) == picked);
        }
    }
}

TEST_CASE("a pickup: the weapon's full ammo and cooldown 0, the box away until tick + 1 + 360, one LootPicked")
{
    const Rig rig;
    WorldState w = emptyWorld(3);
    w.tick = 1234;
    rig.park(w, 6, rig.point(9) + Vec3{0.5f, 0.6f, -0.5f});
    w.karts[6].weaponCooldown = 7; // whatever a hand-built kart holds: the pickup sets it to 0
    // One contender draws no contest: the stream moves by the weapon roll alone.
    Rng reference = Rng::fromRaw(w.rngState, w.rngInc);
    (void)reference.nextBelow(kWeightSum);

    const std::vector<SimEvent> events = rig.loot(w);
    const KartState& k = w.karts[6];
    REQUIRE(k.weapon >= weaponId(WeaponKind::Stinger));
    REQUIRE(k.weapon <= weaponId(WeaponKind::SpikeRing));
    CHECK(k.ammo == weaponDef(static_cast<WeaponKind>(k.weapon)).ammo);
    CHECK(k.weaponCooldown == 0);
    CHECK(w.match.lootReadyTick[9] == 1234 + 1 + 360);
    REQUIRE(events.size() == 1);
    CHECK(events[0] == SimEvent{1234, EventKind::LootPicked, 6, kNoSeat, k.weapon, 9});
    CHECK(w.rngState == reference.state());
    CHECK(w.rngInc == reference.increment());
    // Every other box is untouched.
    for (std::size_t box = 0; box < w.match.lootReadyTick.size(); ++box) {
        if (box != 9) {
            CHECK(w.match.lootReadyTick[box] == 0);
        }
    }
}

TEST_CASE("holding a weapon blocks a pickup, a spent one included, and the holder is no contender (D5)")
{
    const Rig rig;
    struct Held {
        WeaponKind kind;
        uint8_t ammo;
        uint16_t cooldown;
    };
    const std::array<Held, 6> held{{
        {WeaponKind::TriRockets, 3, 0},
        {WeaponKind::TriRockets, 0, 5},  // spent, its cooldown still running
        {WeaponKind::PocketMines, 0, 0}, // spent: fireWeapons clears it next tick, not stepLoot
        {WeaponKind::Stinger, 120, 0},
        {WeaponKind::Stinger, 40, 2},    // firing
        {WeaponKind::SpikeRing, 0, 100}, // active
    }};
    for (const Held& hold : held) {
        INFO("weapon " << static_cast<int>(hold.kind) << ", ammo " << static_cast<int>(hold.ammo) << ", cooldown "
                       << hold.cooldown);
        WorldState alone = emptyWorld(1);
        rig.park(alone, 0, rig.point(2) + Vec3{0.0f, 0.6f, 0.0f});
        alone.karts[0].weapon = weaponId(hold.kind);
        alone.karts[0].ammo = hold.ammo;
        alone.karts[0].weaponCooldown = hold.cooldown;
        const WorldState before = alone;
        CHECK(rig.loot(alone).empty());
        CHECK(alone.karts[0].weapon == before.karts[0].weapon);
        CHECK(alone.karts[0].ammo == before.karts[0].ammo);
        CHECK(alone.karts[0].weaponCooldown == before.karts[0].weaponCooldown);
        CHECK(alone.match.lootReadyTick[2] == 0); // still ready
        CHECK(alone.rngState == before.rngState); // nothing drawn

        // With an empty-handed kart beside it, that one gets the box on every seed.
        for (uint64_t seed = 1; seed <= 64; ++seed) {
            WorldState w = emptyWorld(seed);
            rig.park(w, 0, rig.point(2) + Vec3{0.0f, 0.6f, 0.0f});
            rig.park(w, 1, rig.point(2) + Vec3{1.0f, 0.6f, 0.0f});
            w.karts[0].weapon = weaponId(hold.kind);
            w.karts[0].ammo = hold.ammo;
            w.karts[0].weaponCooldown = hold.cooldown;
            const std::vector<SimEvent> events = rig.loot(w);
            REQUIRE(events.size() == 1);
            CHECK(events[0].seatA == 1);
            CHECK(w.karts[0].weapon == weaponId(hold.kind));
            CHECK(w.karts[0].ammo == hold.ammo);
        }
    }
}

TEST_CASE("a contested box goes to a PCG draw among the contenders, never to the lower seat: each wins over 64 seeds")
{
    const Rig rig;
    std::array<int, 2> wins{};
    for (uint64_t seed = 1; seed <= 64; ++seed) {
        INFO("seed " << seed);
        WorldState w = emptyWorld(seed);
        rig.park(w, 2, rig.point(1) + Vec3{-1.0f, 0.6f, 0.0f});
        rig.park(w, 5, rig.point(1) + Vec3{1.0f, 0.6f, 0.5f});
        // The draw among the contenders in seat order, then the weapon roll, from the world's own stream.
        Rng reference = Rng::fromRaw(w.rngState, w.rngInc);
        const uint32_t winner = reference.nextBelow(2);
        (void)reference.nextBelow(kWeightSum);

        const std::vector<SimEvent> events = rig.loot(w);
        REQUIRE(events.size() == 1);
        const uint8_t seat = winner == 0 ? 2 : 5;
        const uint8_t loser = winner == 0 ? 5 : 2;
        CHECK(events[0].seatA == seat);
        CHECK(w.karts[seat].weapon != weaponId(WeaponKind::None));
        CHECK(w.karts[loser].weapon == weaponId(WeaponKind::None));
        CHECK(w.rngState == reference.state());
        CHECK(w.rngInc == reference.increment());
        ++wins[winner];
    }
    CHECK(wins[0] >= 1);
    CHECK(wins[1] >= 1);
}

TEST_CASE("10,000 seeded rolls are within 2 percentage points of the weights, which are the rules' data (D11)")
{
    const Rig rig;
    const auto roll = [&rig](const MatchRules& rules, int rolls) {
        std::array<int, kWeaponKinds> counts{};
        WorldState w = emptyWorld(7);
        rig.park(w, 4, rig.point(0) + Vec3{0.0f, 0.6f, 0.0f});
        for (int i = 0; i < rolls; ++i) {
            w.karts[4].weapon = weaponId(WeaponKind::None);
            w.match.lootReadyTick[0] = 0;
            REQUIRE(rig.loot(w, &rules).size() == 1);
            ++counts[w.karts[4].weapon];
        }
        return counts;
    };
    const MatchRules rules = combatRules();
    const std::array<int, kWeaponKinds> counts = roll(rules, 10000);
    CHECK(counts[0] == 0); // never None
    for (int kind = 1; kind < kWeaponKinds; ++kind) {
        INFO("weapon " << kind << ": " << counts[kind] << " of 10,000");
        CHECK(std::abs(counts[kind] / 100.0 - rules.lootWeights[kind]) <= 2.0);
    }

    MatchRules minesOnly = combatRules();
    minesOnly.lootWeights = {0, 0, 0, 1, 0};
    const std::array<int, kWeaponKinds> mines = roll(minesOnly, 50);
    CHECK(mines[weaponId(WeaponKind::PocketMines)] == 50);
}

TEST_CASE("the box is away for exactly 360 ticks, then ready, then written as 0: before and after the end")
{
    const Rig rig;
    struct Variant {
        uint32_t matchTicks;
        bool emptyHanded; // the kart on the box spends its weapon at once, so it can take the box again
        std::vector<Tick> pickups;
    };
    const std::array<Variant, 3> variants{{
        {180 * kTickHz, true, {100, 461}},
        {180 * kTickHz, false, {100}},
        {300, true, {100}}, // over at 300: the box comes back at 461 all the same, and nobody takes it
    }};
    for (const Variant& v : variants) {
        INFO("matchTicks " << v.matchTicks << ", empty-handed " << v.emptyHanded);
        const MatchRules rules = combatRules(v.matchTicks);
        WorldState w = emptyWorld(11);
        w.tick = 100;
        rig.park(w, 2, rig.point(4) + Vec3{0.0f, 0.6f, 0.0f});
        std::vector<Tick> pickups;
        while (w.tick < 700) { // short of a third pickup at 822
            for (const SimEvent& e : rig.loot(w, &rules)) {
                CHECK(e.kind == EventKind::LootPicked);
                pickups.push_back(e.tick);
            }
            ++w.tick; // the state after the step
            if (v.emptyHanded) {
                w.karts[2].weapon = weaponId(WeaponKind::None);
            }
            const Tick s = w.tick;
            const uint32_t ready = w.match.lootReadyTick[4];
            if (s <= 461) {
                CHECK(ready == 461); // the pickup at 100, plus 1, plus 360
                CHECK(lootReady(w.match, 4, s) == (s == 461));
            } else if (pickups.size() == 2) {
                CHECK(ready == 461 + 1 + 360); // taken again at 461
            } else {
                CHECK(ready == 0); // never earlier than the state's own tick (review minor 1)
            }
        }
        CHECK(pickups == v.pickups);
    }
}

TEST_CASE("a wrecked or an inactive kart cannot pick up, and after matchOver nobody does")
{
    const Rig rig;
    WorldState w = emptyWorld(1);
    rig.park(w, 0, rig.point(3) + Vec3{0.0f, 0.6f, 0.0f});
    w.karts[0].life = LifeState::Wrecked;
    w.karts[1].position = rig.point(3) + Vec3{0.5f, 0.6f, 0.0f}; // a cleared seat, active 0
    const uint64_t rngBefore = w.rngState;
    CHECK(rig.loot(w).empty());
    CHECK(w.karts[0].weapon == weaponId(WeaponKind::None));
    CHECK(w.karts[1].weapon == weaponId(WeaponKind::None));
    CHECK(w.match.lootReadyTick[3] == 0);
    CHECK(w.rngState == rngBefore);

    const MatchRules rules = combatRules(50);
    WorldState end = emptyWorld(1);
    rig.park(end, 0, rig.point(3) + Vec3{0.0f, 0.6f, 0.0f});
    end.tick = 50;
    CHECK(rig.loot(end, &rules).empty());
    CHECK(end.karts[0].weapon == weaponId(WeaponKind::None));
    CHECK(end.match.lootReadyTick[3] == 0);
    end.tick = 49; // the last tick of the match
    CHECK(rig.loot(end, &rules).size() == 1);
}

TEST_CASE("entries past the arena's count stay 0: no box stands at a missing point")
{
    const Rig rig;
    WorldState w = emptyWorld(1);
    rig.park(w, 0, Vec3{0.0f, 0.6f, 0.0f}); // the origin, where an unset point would be
    for (int t = 0; t < 400; ++t) {
        CHECK(rig.loot(w).empty());
        ++w.tick;
    }
    for (std::size_t box = 12; box < w.match.lootReadyTick.size(); ++box) {
        CHECK(w.match.lootReadyTick[box] == 0);
    }
}

TEST_CASE("two runs of the combat tick with one seed are byte-identical, boxes taken again and again")
{
    const MatchRules rules = combatRules();
    constexpr uint64_t kSeed = 19;
    constexpr int kTicks = 800;
    Simulation a(provingGroundsWorld(), HandlingDef{}, kSeed, rules);
    Simulation b(provingGroundsWorld(), HandlingDef{}, kSeed, rules);
    // One kart on each of the eight outer boxes, facing away from the open site: 31 m or more apart, so no Stinger
    // locks and no rocket meets a kart, and every weapon is used up and the box taken again.
    for (Simulation* sim : {&a, &b}) {
        for (int seat = 0; seat < kMaxKarts; ++seat) {
            const Vec3 p = sim->physics()->lootPoints()[static_cast<std::size_t>(4 + seat)];
            const float yaw = std::atan2(p.x - proving::kOpenSiteCentre.x, p.z - proving::kOpenSiteCentre.z);
            placeKart(sim->state().karts[static_cast<std::size_t>(seat)], sim->handling(),
                      p + Vec3{0.0f, rideHeight(sim->handling()), 0.0f}, yaw, 0.0f);
        }
    }
    std::array<uint8_t, kSerializedWorldBytes> bytesA{}, bytesB{};
    EventBuffer eventsA, eventsB;
    int pickups = 0;
    for (int t = 0; t < kTicks; ++t) {
        KartInputs inputs{};
        if (t % 20 == 0) {
            inputs.fill(kPress);
        }
        eventsA.clear();
        eventsB.clear();
        a.step(inputs, eventsA);
        b.step(inputs, eventsB);
        REQUIRE(serializeWorld(a.state(), bytesA) == kSerializedWorldBytes);
        REQUIRE(serializeWorld(b.state(), bytesB) == kSerializedWorldBytes);
        INFO("tick " << t);
        REQUIRE(bytesA == bytesB);
        REQUIRE(std::equal(eventsA.view().begin(), eventsA.view().end(), eventsB.view().begin(), eventsB.view().end()));
        pickups += static_cast<int>(std::count_if(eventsA.view().begin(), eventsA.view().end(),
                                                  [](const SimEvent& e) { return e.kind == EventKind::LootPicked; }));
        for (std::size_t box = 12; box < kMaxLootBoxes; ++box) {
            CHECK(a.state().match.lootReadyTick[box] == 0);
        }
    }
    MESSAGE("pickups in " << kTicks << " ticks: " << pickups);
    CHECK(pickups >= 2 * kMaxKarts); // every kart took a box at tick 0 and again once its first weapon was spent
}
} // TEST_SUITE("sim/loot")
