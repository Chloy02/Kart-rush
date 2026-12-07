// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M3 Task 4: the Stinger's rounds. fireStingerRound locks the nearest live enemy within 30 m of the kart and 35° of
// its forward, with a line of sight from the kart's centre, and pushes one entry per locked round with D4's dithered
// amount, the 0s included (I4). Most cases call it directly, with an explicit round index, as fireWeapons would.
#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"
#include "core/Vec3.hpp"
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
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <doctest/doctest.h>
#include <memory>
#include <utility>

using namespace kr::sim;
using kr::core::ScopedSimFpState;
using kr::core::Vec3;
using kr::test::KartInputs;
using kr::test::provingGroundsWorld;

namespace {

constexpr uint64_t kSeed = 1;
constexpr uint8_t kShooter = 2;
constexpr float kDegToRad = 0.017453292f;

// A world, the shooter alone in it, and the context a direct call reads. The floating-point state is the first member
// (MatchPhases.hpp: a test that calls a phase function holds it itself).
struct Rig {
    ScopedSimFpState fpState;
    std::shared_ptr<const PhysicsWorld> world;
    HandlingDef h;
    std::unique_ptr<ChassisSweeper> sweeper;
    StepContext ctx;
    WorldState w = emptyWorld(kSeed);
    float shooterYaw;

    // The shooter at `at` (its ground at y = 0), facing `yawRad`.
    explicit Rig(Vec3 at = {proving::kOpenX, 0.0f, 0.0f}, float yawRad = 0.0f,
                 std::shared_ptr<const PhysicsWorld> on = provingGroundsWorld())
        : world(std::move(on)), sweeper(makeArenaSweeper(*world, h)), ctx{*world, h, *sweeper}, shooterYaw(yawRad)
    {
        placeKart(w.karts[kShooter], h, {at.x, rideHeight(h), at.z}, yawRad, 0.0f);
    }

    // A live kart at rest at ground point `at`, facing +z.
    void place(uint8_t seat, Vec3 at) { placeKart(w.karts[seat], h, {at.x, rideHeight(h), at.z}, 0.0f, 0.0f); }

    // A live kart `dist` m from the shooter's centre, `offDeg` degrees off its forward (positive towards +x at yaw 0).
    // libm is fine here: this is the test's own geometry, not the simulation's.
    void placeAt(uint8_t seat, float dist, float offDeg)
    {
        const float a = shooterYaw + offDeg * kDegToRad;
        const Vec3 c = w.karts[kShooter].position;
        place(seat, {c.x + dist * std::sin(a), 0.0f, c.z + dist * std::cos(a)});
    }

    // Round `round` of the shooter's Stinger, into `into`.
    void fire(DamageList& into, uint8_t round = 0) { fireStingerRound(ctx, w, kShooter, round, into); }

    [[nodiscard]] DamageList fire(uint8_t round = 0)
    {
        DamageList d;
        fire(d, round);
        return d;
    }
};

// The one entry a locked round pushes, checked whole: on `victim`, from the shooter, a Stinger hit, never lethal.
void checkLocked(const DamageList& d, uint8_t victim, uint8_t amount)
{
    REQUIRE(d.count == 1);
    CHECK(d.items[0].victim == victim);
    CHECK(d.items[0].attacker == kShooter);
    CHECK(d.items[0].amount == amount);
    CHECK(d.items[0].cause == DamageCause::Stinger);
    CHECK_FALSE(d.items[0].lethal);
    CHECK(d.dropped == 0);
}

// The amounts of all 120 rounds on one target `dist` m dead ahead, each round's entry checked to be on it.
[[nodiscard]] std::array<int, kStingerRounds> magazineAt(float dist)
{
    Rig rig;
    rig.placeAt(5, dist, 0.0f);
    std::array<int, kStingerRounds> amounts{};
    for (int n = 0; n < kStingerRounds; ++n) {
        const DamageList d = rig.fire(static_cast<uint8_t>(n));
        REQUIRE(d.count == 1);
        REQUIRE(d.items[0].victim == 5);
        amounts[n] = d.items[0].amount;
    }
    return amounts;
}

[[nodiscard]] int sum(const std::array<int, kStingerRounds>& amounts)
{
    int total = 0;
    for (const int a : amounts) {
        total += a;
    }
    return total;
}

// A 100 m floor with its top at y = 0, and a pillar 2 m wide, 3 m tall and 1 m deep standing across x = 0 at z = 6.
[[nodiscard]] std::shared_ptr<const PhysicsWorld> pillarWorld()
{
    ArenaDef arena;
    arena.name = "stinger pillar";
    arena.parts.emplace_back(BoxPart{{0.0f, -1.0f, 0.0f}, {50.0f, 1.0f, 50.0f}});
    arena.parts.emplace_back(BoxPart{{0.0f, 1.5f, 6.0f}, {1.0f, 1.5f, 0.5f}});
    return std::make_shared<const PhysicsWorld>(arena, HandlingDef{});
}

} // namespace

TEST_SUITE("sim/stinger") {
TEST_CASE("a round locks the nearest live enemy in the cone, whatever the seats' order")
{
    Rig rig;
    rig.placeAt(0, 12.0f, 0.0f);   // in the cone, but farther
    rig.placeAt(5, 8.0f, -20.0f);  // the nearest in the cone
    rig.placeAt(1, 3.0f, 180.0f);  // nearer, but behind
    rig.placeAt(7, 4.0f, 50.0f);   // nearer, but outside the cone
    checkLocked(rig.fire(), 5, 1); // round 0 at 8 m: a full-damage round
}

TEST_CASE("the cone is 35 degrees either side of the kart's forward, whichever way the kart faces")
{
    for (const float yaw : {0.0f, 2.0f}) {
        Rig rig({proving::kOpenX, 0.0f, 0.0f}, yaw);
        for (const float off : {-34.0f, 34.0f}) {
            CAPTURE(yaw);
            CAPTURE(off);
            rig.placeAt(4, 10.0f, off);
            checkLocked(rig.fire(), 4, 1);
        }
        for (const float off : {-36.0f, 36.0f, 90.0f, 180.0f}) {
            CAPTURE(yaw);
            CAPTURE(off);
            rig.placeAt(4, 10.0f, off);
            CHECK(rig.fire().count == 0);
        }
    }
}

TEST_CASE("an enemy 30 m away is in range, and one beyond 30 m is not")
{
    Rig rig;
    rig.placeAt(3, 30.0f, 0.0f);
    checkLocked(rig.fire(1), 3, 1); // round 1 at 30 m: floor(2 x 0.5) - floor(1 x 0.5) = 1
    rig.placeAt(3, 30.5f, 0.0f);
    CHECK(rig.fire(1).count == 0);
}

TEST_CASE("Proving Grounds' long wall blocks the line of sight")
{
    // Facing -z, 9 m in front of the wall's face (z = -159; the wall is 1 m thick and 3 m tall).
    Rig rig({60.0f, 0.0f, -150.0f}, kr::core::kPi);
    rig.place(6, {60.0f, 0.0f, -156.0f}); // in front of the wall: seen
    checkLocked(rig.fire(), 6, 1);
    rig.place(6, {60.0f, 0.0f, -170.0f}); // behind it, 20 m away and dead ahead: hidden
    CHECK(rig.fire().count == 0);
}

TEST_CASE("the line of sight starts at the kart's centre: no lock through a wall its nose touches (review I1)")
{
    for (const float face : {proving::kWallFaceZ, proving::kMeshWallFaceZ}) { // the 1 m box, the one-sided mesh
        CAPTURE(face);
        // Facing -z, the capsule's front (1.0 m ahead of the centre) 1 mm from the face: the muzzle is past it.
        Rig rig({60.0f, 0.0f, face + 1.001f}, kr::core::kPi);
        REQUIRE(muzzle(rig.w.karts[kShooter]).z < face);
        rig.place(6, {60.0f, 0.0f, face - 12.0f}); // 12 m behind the wall, dead ahead
        CHECK(rig.fire().count == 0);
    }
}

TEST_CASE("the nearest enemy in sight is locked, past a nearer one hidden behind a pillar")
{
    Rig rig({0.0f, 0.0f, 0.0f}, 0.0f, pillarWorld());
    rig.place(0, {0.0f, 0.0f, 10.0f}); // 10 m, dead ahead, behind the pillar
    rig.place(6, {6.0f, 0.0f, 14.0f}); // 15.2 m, 23 degrees off, in sight past the pillar's edge
    // At 15.2 m f is about 222.5 (in 1/256): round 0 deals 0, and still pushes its entry.
    checkLocked(rig.fire(), 6, 0);
    rig.w.karts[6].life = LifeState::Wrecked;
    CHECK(rig.fire().count == 0); // the hidden one is never locked
}

TEST_CASE("the shooter never locks itself, and a wrecked or empty seat is no target")
{
    Rig rig;
    CHECK(rig.fire().count == 0); // alone: its own centre is 0 m away, inside any cone
    rig.placeAt(0, 5.0f, 0.0f);
    rig.w.karts[0].life = LifeState::Wrecked;
    rig.w.karts[3].position = rig.w.karts[0].position; // an empty seat, even one whose bytes put it in the cone
    rig.placeAt(4, 15.0f, 0.0f);
    checkLocked(rig.fire(), 4, 0); // the nearest live enemy, past the wreck; round 0 at 15 m (f = 224) deals 0
}

TEST_CASE("a shielded enemy is still locked: applyDamage drops its damage later")
{
    Rig rig;
    rig.placeAt(1, 7.0f, 10.0f);
    rig.w.karts[1].invulnTicks = 120;
    checkLocked(rig.fire(), 1, 1);
}

TEST_CASE("at 20 m rounds 0 to 7 deal exactly 0, 1, 1, 1, 0, 1, 1, 1, one entry each, the 0s included (D4, I4)")
{
    Rig rig;
    rig.placeAt(3, 20.0f, 0.0f);
    DamageList d;
    for (int n = 0; n < 8; ++n) {
        rig.fire(d, static_cast<uint8_t>(n));
    }
    REQUIRE(d.count == 8);
    constexpr std::array<uint8_t, 8> kExpected{0, 1, 1, 1, 0, 1, 1, 1};
    for (int n = 0; n < 8; ++n) {
        CAPTURE(n);
        CHECK(d.items[n].victim == 3);
        CHECK(d.items[n].attacker == kShooter);
        CHECK(d.items[n].amount == kExpected[n]);
        CHECK(d.items[n].cause == DamageCause::Stinger);
    }
}

TEST_CASE("every round deals 1 up to 10 m; a magazine deals 90 at 20 m and 60 at 30 m (D4: the average, exactly)")
{
    for (const float dist : {5.0f, 10.0f}) {
        CAPTURE(dist);
        for (const int a : magazineAt(dist)) {
            CHECK(a == 1);
        }
    }
    CHECK(std::abs(sum(magazineAt(20.0f)) - 90) <= 1);
    CHECK(std::abs(sum(magazineAt(30.0f)) - 60) <= 1);
}

TEST_CASE("a firing Stinger adds no SimEvent through the combat step")
{
    MatchRules rules;
    rules.combat = true;
    Simulation sim(provingGroundsWorld(), HandlingDef{}, kSeed, rules);
    KartState& shooter = sim.state().karts[0];
    placeKart(shooter, sim.handling(), {proving::kOpenX, rideHeight(sim.handling()), 0.0f}, 0.0f, 0.0f);
    placeKart(sim.state().karts[1], sim.handling(), {proving::kOpenX, rideHeight(sim.handling()), 6.0f}, 0.0f, 0.0f);
    shooter.weapon = static_cast<uint8_t>(WeaponKind::Stinger);
    shooter.ammo = kStingerRounds;
    constexpr InputCmd kPress{0, 0, kFireHeld | kFirePressed, 0};
    EventBuffer events;
    for (int t = 0; t < 30; ++t) {
        KartInputs inputs{};
        inputs[0] = t == 0 ? kPress : InputCmd{};
        events.clear();
        sim.step(inputs, events);
        CAPTURE(t);
        CHECK(events.view().empty());
    }
    CHECK(sim.state().karts[0].ammo == kStingerRounds - 10); // 10 rounds fired, on ticks 0, 3, ..., 27
}

TEST_CASE("through the combat step, rounds 0 to 7 at 20 m leave 100, 99, 98, 97, 97, 96, 95, 94 HP (review M2)")
{
    // fireWeapons passes n = 120 - ammo, read before the decrement: at 20 m (f = 192) D4 deals 0, 1, 1, 1, 0, 1, 1, 1.
    // Any other index shifts the 0s, which the direct calls above cannot see.
    MatchRules rules;
    rules.combat = true;
    Simulation sim(provingGroundsWorld(), HandlingDef{}, kSeed, rules);
    const HandlingDef& h = sim.handling();
    KartState& shooter = sim.state().karts[0];
    placeKart(shooter, h, {proving::kOpenX, rideHeight(h), 0.0f}, 0.0f, 0.0f);
    placeKart(sim.state().karts[1], h, {proving::kOpenX, rideHeight(h), 20.0f}, 0.0f, 0.0f);
    shooter.weapon = static_cast<uint8_t>(WeaponKind::Stinger);
    shooter.ammo = kStingerRounds;
    constexpr InputCmd kPress{0, 0, kFireHeld | kFirePressed, 0};
    constexpr std::array<int, 8> kHealthAfter{100, 99, 98, 97, 97, 96, 95, 94};
    EventBuffer events;
    for (int t = 0; t < 22; ++t) { // round n fires on tick 3n
        KartInputs inputs{};
        inputs[0] = t == 0 ? kPress : InputCmd{};
        events.clear();
        sim.step(inputs, events);
        if (t % 3 == 0) {
            CAPTURE(t);
            CHECK(int{sim.state().karts[1].health} == kHealthAfter[static_cast<std::size_t>(t / 3)]);
            CHECK(int{sim.state().karts[1].lastAttacker} == 0); // every round locked, the 0s included (I4)
        }
    }
}
} // TEST_SUITE("sim/stinger")
