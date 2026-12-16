// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M6 Task 11: the Sentry (D15), through the whole combat tick under v1MatchRules. A press deploys it 2 m behind the
// kart; it falls and rests where it first touches the arena; resting, it fires a round of 2 every 10 ticks at the
// nearest live enemy of its owner within 25 m and in sight. Rounds are entries, not entities, and emit no event. It
// lives 600 ticks, and a second one evicts the first (the per-owner deployable cap of 1).
#include "core/MathUtil.hpp"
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

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <vector>

using namespace kr::sim;
using kr::core::kPi;
using kr::core::Vec3;
using kr::test::KartInputs;
using kr::test::provingGroundsWorld;

namespace {

constexpr uint8_t kOwner = 0;
constexpr InputCmd kPress{0, 0, kFireHeld | kFirePressed, 0};

// A v1 match on Proving Grounds with only the karts a case puts in it.
struct Rig {
    Simulation sim{provingGroundsWorld(), HandlingDef{}, 1, v1MatchRules()};
    EventBuffer events;

    // A live kart at rest on ground point `at` (its y the ground's), facing `yawRad` (0: +z).
    void put(uint8_t seat, Vec3 at, float yawRad = 0.0f)
    {
        placeKart(sim.state().karts[seat], sim.handling(), {at.x, at.y + rideHeight(sim.handling()), at.z}, yawRad,
                  0.0f);
    }

    void giveSentry()
    {
        KartState& k = sim.state().karts[kOwner];
        k.weapon = static_cast<uint8_t>(WeaponKind::Sentry);
        k.ammo = weaponDef(WeaponKind::Sentry).ammo;
        k.weaponCooldown = 0;
    }

    void step(InputCmd owner = {})
    {
        KartInputs inputs{};
        inputs[kOwner] = owner;
        events.clear();
        sim.step(inputs, events);
    }

    // Gives the owner a Sentry and presses fire: the turret is born in this tick.
    void deploy()
    {
        giveSentry();
        step(kPress);
    }

    // Steps until the owner's turret rests, at most `limit` ticks; returns how many it took.
    int stepUntilResting(int limit = 60)
    {
        for (int t = 1; t <= limit; ++t) {
            step();
            if (sentry() != nullptr && (sentry()->flags & kEntityResting) != 0) {
                return t;
            }
        }
        return -1;
    }

    [[nodiscard]] const EntityState* sentry() const
    {
        const WorldState& w = sim.state();
        const auto* e = std::find_if(w.entities.begin(), w.entities.begin() + w.entityCount,
                                     [](const EntityState& s) { return s.kind == EntityKind::Sentry; });
        return e == w.entities.begin() + w.entityCount ? nullptr : e;
    }

    [[nodiscard]] const KartState& kart(uint8_t seat) const { return sim.state().karts[seat]; }

    [[nodiscard]] int count(EventKind kind) const
    {
        return static_cast<int>(
            std::ranges::count_if(events.view(), [kind](const SimEvent& e) { return e.kind == kind; }));
    }

    // The health each seat in `seats` has lost over `ticks` more ticks, and the ticks (counted from 1) on which each
    // lost any; also whether any of those ticks had an event.
    struct Watch {
        std::array<int, kMaxKarts> lost{};
        std::array<std::vector<int>, kMaxKarts> hitTicks;
        bool anyEvent = false;
    };
    Watch watch(int ticks)
    {
        Watch out;
        for (int t = 1; t <= ticks; ++t) {
            std::array<uint8_t, kMaxKarts> before{};
            for (uint8_t s = 0; s < kMaxKarts; ++s) {
                before[s] = kart(s).health;
            }
            step();
            out.anyEvent = out.anyEvent || events.count > 0;
            for (uint8_t s = 0; s < kMaxKarts; ++s) {
                if (kart(s).health != before[s]) {
                    out.lost[s] += before[s] - kart(s).health;
                    out.hitTicks[s].push_back(t);
                }
            }
        }
        return out;
    }
};

// The open site, north of its loot points: the owner faces +z at z = 25, so its turret rests at (kOpenX, 0.5, 23).
constexpr Vec3 kOwnerAt{proving::kOpenX, 0.0f, 25.0f};
constexpr Vec3 kTurretGround{proving::kOpenX, 0.0f, 23.0f};

[[nodiscard]] Vec3 eastOfTurret(float metres)
{
    return {kTurretGround.x + metres, 0.0f, kTurretGround.z};
}

} // namespace

TEST_SUITE("sim/sentry") {
TEST_CASE("a press deploys one Sentry 2 m behind the kart, which rests on the floor within 60 ticks and stays put")
{
    Rig rig;
    rig.put(kOwner, kOwnerAt);
    rig.deploy();
    CHECK(rig.count(EventKind::EntitySpawned) == 1);
    REQUIRE(rig.sentry() != nullptr);
    const EntityState first = *rig.sentry();
    CHECK(int{first.ownerSeat} == kOwner);
    CHECK(first.position.x == doctest::Approx(kTurretGround.x).epsilon(1e-4));
    CHECK(first.position.z == doctest::Approx(kTurretGround.z).epsilon(1e-4));
    CHECK(int{first.ticksLeft} == 599); // 600, counted once by the deploy tick

    const int ticks = rig.stepUntilResting();
    MESSAGE("rested " << ticks << " ticks after the deploy tick");
    REQUIRE(ticks >= 0);
    const EntityState rest = *rig.sentry();
    CHECK(rest.position.x == doctest::Approx(kTurretGround.x).epsilon(1e-4));
    CHECK(rest.position.z == doctest::Approx(kTurretGround.z).epsilon(1e-4));
    CHECK(rest.position.y == doctest::Approx(0.5f).epsilon(0.02)); // its radius above the floor's top
    CHECK(rest.velocity == Vec3{});
    for (int t = 0; t < 30; ++t) { // alone, it never moves again
        rig.step();
        CHECK(rig.sentry()->position == rest.position);
        CHECK(rig.sentry()->flags == rest.flags);
    }
}

TEST_CASE("a Sentry deployed off a ledge falls and rests on the floor below")
{
    Rig rig;
    // On the 1 m ledge, facing -z, 1.2 m from its +z edge: the turret is deployed 0.8 m past the edge.
    rig.put(kOwner, {40.0f, proving::kLedgeTop, proving::kLedgeZ1 - 1.2f}, kPi);
    rig.deploy();
    REQUIRE(rig.sentry() != nullptr);
    CHECK(rig.sentry()->position.z == doctest::Approx(proving::kLedgeZ1 + 0.8f).epsilon(1e-3));
    const int ticks = rig.stepUntilResting();
    MESSAGE("fell for " << ticks << " ticks");
    REQUIRE(ticks >= 10); // a 1.1 m fall takes about 22 ticks
    CHECK(rig.sentry()->position.y == doctest::Approx(0.5f).epsilon(0.02));
}

TEST_CASE("a Sentry deployed with the kart's tail against a wall rests on the kart's side of it (review I1)")
{
    Rig rig;
    // Facing +z, away from the long wall, the capsule's tail (1.0 m behind the centre) 1 mm from its face: the deploy
    // point, 2 m behind the centre, is past the face.
    rig.put(kOwner, {60.0f, 0.0f, proving::kWallFaceZ + 1.001f});
    rig.deploy();
    REQUIRE(rig.stepUntilResting() >= 0);
    CHECK(rig.sentry()->position.z > proving::kWallFaceZ);
    CHECK(rig.sentry()->position.y == doctest::Approx(0.5f).epsilon(0.02));
}

TEST_CASE("it fires a round of 2 every 10 ticks at the nearest enemy, with no event; then at the next nearest")
{
    Rig rig;
    rig.put(kOwner, kOwnerAt);
    rig.put(3, eastOfTurret(8.0f));   // the nearest
    rig.put(6, eastOfTurret(-12.0f)); // farther, also in sight
    rig.deploy();
    REQUIRE(rig.stepUntilResting() >= 0);
    const Rig::Watch w = rig.watch(100);
    MESSAGE("seat 3 was hit " << w.hitTicks[3].size() << " times in 100 ticks");
    REQUIRE(w.hitTicks[3].size() == 10);
    for (std::size_t i = 1; i < w.hitTicks[3].size(); ++i) {
        CHECK(w.hitTicks[3][i] - w.hitTicks[3][i - 1] == 10);
    }
    CHECK(w.lost[3] == 20); // 2 a round
    CHECK(w.lost[6] == 0);
    CHECK(w.lost[kOwner] == 0);
    CHECK(rig.kart(3).lastAttacker == kOwner);
    CHECK_FALSE(w.anyEvent);

    // The nearest one out of range (a wreck would respawn, shielded, maybe nearer): the farther one is next.
    rig.put(3, eastOfTurret(60.0f));
    const Rig::Watch next = rig.watch(30);
    CHECK(next.lost[3] == 0);
    CHECK(next.lost[6] == 6);
    CHECK(rig.kart(6).lastAttacker == kOwner);
}

TEST_CASE("it never fires at its owner, even the nearest kart: the enemy beyond it is hit")
{
    Rig rig;
    rig.put(kOwner, kOwnerAt); // 2 m from its turret
    rig.put(5, eastOfTurret(10.0f));
    rig.deploy();
    REQUIRE(rig.stepUntilResting() >= 0);
    const Rig::Watch w = rig.watch(40);
    CHECK(w.lost[5] == 8);
    CHECK(w.lost[kOwner] == 0);
    CHECK(rig.kart(kOwner).lastAttacker == -1);
}

TEST_CASE("it fires at an enemy 24 m away, never at one 26 m away")
{
    for (const float metres : {24.0f, 26.0f}) {
        CAPTURE(metres);
        Rig rig;
        rig.put(kOwner, kOwnerAt);
        rig.put(2, eastOfTurret(metres));
        rig.deploy();
        REQUIRE(rig.stepUntilResting() >= 0);
        CHECK(rig.watch(60).lost[2] == (metres < 25.0f ? 12 : 0));
    }
}

TEST_CASE("Proving Grounds' long wall blocks its sight")
{
    for (const bool hidden : {true, false}) {
        CAPTURE(hidden);
        Rig rig;
        // Facing +z, 7 m in front of the wall's face (z = -159; 1 m thick, 3 m tall): the turret rests 5 m from it.
        rig.put(kOwner, {60.0f, 0.0f, proving::kWallFaceZ + 7.0f});
        rig.put(4, hidden ? Vec3{60.0f, 0.0f, proving::kWallFaceZ - 10.0f}
                          : Vec3{70.0f, 0.0f, proving::kWallFaceZ + 5.0f});
        rig.deploy();
        REQUIRE(rig.stepUntilResting() >= 0);
        CHECK(rig.watch(60).lost[4] == (hidden ? 0 : 12));
        CHECK(rig.kart(4).position.y > 0.3f); // on the floor, not fallen away out of sight
    }
}

TEST_CASE("it despawns 600 ticks after its deploy tick began")
{
    Rig rig;
    rig.put(kOwner, kOwnerAt);
    rig.deploy(); // tick 1 of 600
    for (int t = 2; t < 600; ++t) {
        rig.step();
    }
    REQUIRE(rig.sentry() != nullptr);
    CHECK(int{rig.sentry()->ticksLeft} == 1);
    rig.step(); // tick 600
    CHECK(rig.sentry() == nullptr);
    CHECK(rig.count(EventKind::EntityDespawned) == 1);
}

TEST_CASE("a second Sentry evicts the first (one deployable per owner)")
{
    Rig rig;
    rig.put(kOwner, kOwnerAt);
    rig.deploy();
    REQUIRE(rig.sentry() != nullptr);
    const uint32_t first = rig.sentry()->id;
    for (int t = 0; t < 20; ++t) { // the spent weapon clears once its 15-tick cooldown is out
        rig.step();
    }
    REQUIRE(int{rig.kart(kOwner).weapon} == 0);
    rig.deploy();
    CHECK(rig.count(EventKind::EntityEvicted) == 1);
    CHECK(rig.count(EventKind::EntitySpawned) == 1);
    CHECK(rig.sim.state().entityCount == 1);
    REQUIRE(rig.sentry() != nullptr);
    CHECK(rig.sentry()->id != first);
    CHECK(rig.sentry()->spawnTick == rig.sim.state().tick - 1);
}
} // TEST_SUITE("sim/sentry")
