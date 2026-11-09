// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The entity-collision module (Task 13, S1's phaseEntities): a swept sphere against the karts' chassis capsules, each
// in its own start-of-tick frame, sorted by (fraction, seat). No arena and no Jolt: the karts are placed by hand.
#include "sim/world/EntityCollision.hpp"

#include "core/FpEnv.hpp"
#include "core/Vec3.hpp"
#include "sim/Phases.hpp"
#include "sim/SimTypes.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "support/MathTestSupport.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <span>

using namespace kr::sim;
using kr::core::ScopedSimFpState;
using kr::core::Vec3;
using kr::test::kNaN;

namespace {

// A row of karts and what the sweep needs to know about each one's tick. Every kart starts the tick where it is, which
// a case changes with move() for a kart that travelled.
struct Karts {
    HandlingDef h;
    std::array<KartState, kMaxKarts> state{};
    std::array<KartScratch, kMaxKarts> scratch{};
    std::array<EntityKartHit, kMaxKarts> hits{};

    Karts()
    {
        for (KartState& k : state) {
            clearKart(k);
        }
    }

    void place(std::size_t seat, Vec3 position, float yawRad = 0.0f)
    {
        placeKart(state[seat], h, position, yawRad, 0.0f);
        scratch[seat].startPosition = position;
    }

    // The kart moves by `by` within the tick, from where it began.
    void move(std::size_t seat, Vec3 by) { state[seat].position += by; }

    int sweep(Vec3 start, Vec3 delta, float radius, uint8_t ignoreSeat = kNoSeat)
    {
        return sweepEntityVsKarts(start, delta, radius, h, state, scratch, ignoreSeat, hits);
    }
};

constexpr float kRocketRadius = 0.25f;

} // namespace

TEST_SUITE("sim/entity-phase") {
TEST_CASE("sweepEntityVsKarts: a rocket at 60 m/s is hit on its crossing tick, at the analytic fraction")
{
    const ScopedSimFpState fpState;
    Karts k;
    k.place(0, {0.0f, 0.6f, 0.0f}); // axis along z from -0.55 to 0.55, so its side is 0.45 m from the axis
    const float contact = kRocketRadius + k.h.chassisRadius; // 0.70 m from the axis

    // Broadside, along +x from x = -4.2: one metre per tick. It reaches x = -0.70 inside the fourth tick, which
    // starts at x = -1.2, so the fraction is (-0.70 + 1.2) / 1 = 0.5; the three ticks before it end short of it.
    int hitTick = -1;
    float fraction = -1.0f;
    for (int tick = 0; tick < 8 && hitTick < 0; ++tick) {
        const Vec3 start{-4.2f + static_cast<float>(tick), 0.6f, 0.0f};
        if (k.sweep(start, {1.0f, 0.0f, 0.0f}, kRocketRadius) == 1) {
            hitTick = tick;
            fraction = k.hits[0].fraction;
        }
    }
    CHECK(hitTick == 3);
    CHECK(kr::test::nearlyEqual(fraction, 1.2f - contact, 1e-3f)); // 0.5

    // End-on, along +z into the front cap: the axis ends at z = -0.55, so contact is at z = -0.55 - 0.70 = -1.25, and
    // from z = -2.0 that is 0.75 of the metre.
    REQUIRE(k.sweep({0.0f, 0.6f, -2.0f}, {0.0f, 0.0f, 1.0f}, kRocketRadius) == 1);
    CHECK(kr::test::nearlyEqual(k.hits[0].fraction, 2.0f - (k.h.chassisHalfLen + contact), 1e-3f)); // 0.75
    CHECK(int{k.hits[0].seat} == 0);
}

TEST_CASE("sweepEntityVsKarts: a kart that passed through the sphere's place in one tick is hit in its start frame")
{
    const ScopedSimFpState fpState;
    Karts k;
    k.place(0, {-2.0f, 0.6f, 0.0f});
    k.move(0, {4.0f, 0.0f, 0.0f}); // it ends at x = 2, past a sphere parked at the origin, which only its path crosses
    // In the kart's start frame the sphere moves from x = 2 to x = -2; it touches at 0.70, 1.3 m into the 4 m.
    REQUIRE(k.sweep({0.0f, 0.6f, 0.0f}, {0.0f, 0.0f, 0.0f}, kRocketRadius) == 1);
    CHECK(kr::test::nearlyEqual(k.hits[0].fraction, 0.325f, 1e-3f));

    // Moving the same sphere the way the kart goes halves the closing speed, and the fraction follows the relative
    // motion, not the sphere's own: relative to the kart it travels 4 - 2 = 2 m, and touches 0.70 m from the axis.
    REQUIRE(k.sweep({0.0f, 0.6f, 0.0f}, {2.0f, 0.0f, 0.0f}, kRocketRadius) == 1);
    CHECK(kr::test::nearlyEqual(k.hits[0].fraction, 0.65f, 1e-3f));
}

TEST_CASE("sweepEntityVsKarts: a sphere that starts inside a capsule is hit at fraction exactly 0")
{
    const ScopedSimFpState fpState;
    Karts k;
    k.place(3, {0.0f, 0.6f, 0.0f});
    REQUIRE(k.sweep({0.2f, 0.5f, 0.1f}, {0.0f, 0.0f, 0.5f}, kRocketRadius) == 1);
    CHECK(k.hits[0].fraction == 0.0f);
    CHECK(int{k.hits[0].seat} == 3);
}

TEST_CASE("sweepEntityVsKarts: a miss, a sphere moving away and an empty row of karts report nothing")
{
    const ScopedSimFpState fpState;
    Karts k;
    CHECK(k.sweep({0.0f, 0.6f, -5.0f}, {0.0f, 0.0f, 10.0f}, kRocketRadius) == 0); // no kart at all
    k.place(0, {0.0f, 0.6f, 0.0f});
    CHECK(k.sweep({3.0f, 0.6f, -5.0f}, {0.0f, 0.0f, 10.0f}, kRocketRadius) == 0);  // passes 3 m to the side
    CHECK(k.sweep({0.0f, 0.6f, -5.0f}, {0.0f, 0.0f, -10.0f}, kRocketRadius) == 0); // moving away
    CHECK(k.sweep({0.0f, 0.6f, -5.0f}, {0.0f, 0.0f, 2.0f}, kRocketRadius) == 0);   // stops short, 2.75 m from it
}

TEST_CASE("sweepEntityVsKarts: ignoreSeat skips that kart only, and an inactive or wrecked kart is not a target")
{
    const ScopedSimFpState fpState;
    Karts k;
    const Vec3 start{-3.0f, 0.6f, 0.0f};
    const Vec3 delta{6.0f, 0.0f, 0.0f};
    k.place(2, {0.0f, 0.6f, 0.0f});
    REQUIRE(k.sweep(start, delta, kRocketRadius) == 1);
    CHECK(k.sweep(start, delta, kRocketRadius, 2) == 0);
    CHECK(k.sweep(start, delta, kRocketRadius, 3) == 1);

    k.place(5, {0.0f, 0.6f, 0.0f});
    REQUIRE(k.sweep(start, delta, kRocketRadius, 2) == 1);
    CHECK(int{k.hits[0].seat} == 5);

    k.state[2].life = LifeState::Wrecked;
    k.state[5].active = 0;
    CHECK(k.sweep(start, delta, kRocketRadius) == 0);
}

TEST_CASE("sweepEntityVsKarts: karts hit at an equal fraction come out sorted by seat, whatever order they are in")
{
    const ScopedSimFpState fpState;
    // The sphere passes between two karts the same distance either side of its path, along +z, so that both are
    // touched at the same moment: the same arithmetic, mirrored.
    Karts k;
    k.place(6, {-1.0f, 0.6f, 4.0f}, 1.5707964f); // yaw 90 degrees: the axis lies along x, across the path
    k.place(1, {1.0f, 0.6f, 4.0f}, -1.5707964f);
    const Vec3 start{0.0f, 0.6f, 0.0f};
    REQUIRE(k.sweep(start, {0.0f, 0.0f, 10.0f}, kRocketRadius) == 2);
    REQUIRE(k.hits[0].fraction == k.hits[1].fraction); // a true tie, not merely a near one
    CHECK(int{k.hits[0].seat} == 1);
    CHECK(int{k.hits[1].seat} == 6);

    // The two karts swap seats: the same geometry, and the order follows the seats.
    k.place(1, {-1.0f, 0.6f, 4.0f}, 1.5707964f);
    k.place(6, {1.0f, 0.6f, 4.0f}, -1.5707964f);
    REQUIRE(k.sweep(start, {0.0f, 0.0f, 10.0f}, kRocketRadius) == 2);
    CHECK(int{k.hits[0].seat} == 1);
    CHECK(int{k.hits[1].seat} == 6);
}

TEST_CASE("sweepEntityVsKarts: karts at one bitwise-identical position tie, and the lower seat comes first")
{
    const ScopedSimFpState fpState;
    Karts k;
    for (const std::size_t seat : {4u, 0u, 7u}) {
        k.place(seat, {0.0f, 0.6f, 0.0f});
    }
    REQUIRE(k.sweep({-3.0f, 0.6f, 0.0f}, {6.0f, 0.0f, 0.0f}, kRocketRadius) == 3);
    CHECK(k.hits[0].fraction == k.hits[1].fraction);
    CHECK(k.hits[1].fraction == k.hits[2].fraction);
    CHECK(int{k.hits[0].seat} == 0);
    CHECK(int{k.hits[1].seat} == 4);
    CHECK(int{k.hits[2].seat} == 7);
}

TEST_CASE("sweepEntityVsKarts: the fraction orders the hits first, and eight karts fill the whole result")
{
    const ScopedSimFpState fpState;
    Karts k;
    // Seat 7 is nearest and seat 0 farthest along +z, so the seats arrive in the opposite order to the fractions.
    for (std::size_t seat = 0; seat < kMaxKarts; ++seat) {
        k.place(seat, {0.0f, 0.6f, 4.0f + 4.0f * static_cast<float>(kMaxKarts - 1 - seat)});
    }
    REQUIRE(k.sweep({0.0f, 0.6f, 0.0f}, {0.0f, 0.0f, 60.0f}, kRocketRadius) == 8);
    for (std::size_t i = 0; i < kMaxKarts; ++i) {
        CHECK(int{k.hits[i].seat} == static_cast<int>(kMaxKarts - 1 - i));
        if (i > 0) {
            CHECK(k.hits[i - 1].fraction < k.hits[i].fraction);
        }
    }
}

TEST_CASE("sweepEntityVsKarts: a NaN in the question gives no hit and no NaN fraction")
{
    const ScopedSimFpState fpState;
    Karts k;
    k.place(0, {0.0f, 0.6f, 0.0f});
    CHECK(k.sweep({kNaN, 0.6f, 0.0f}, {1.0f, 0.0f, 0.0f}, kRocketRadius) == 0);
    CHECK(k.sweep({-5.0f, 0.6f, 0.0f}, {kNaN, 0.0f, 0.0f}, kRocketRadius) == 0);
}

TEST_CASE("kartHitWinsOverArena: the earlier fraction wins and a tie goes to the kart")
{
    CHECK(kartHitWinsOverArena(0.25f, 0.5f));
    CHECK_FALSE(kartHitWinsOverArena(0.5f, 0.25f));
    CHECK(kartHitWinsOverArena(0.5f, 0.5f));
    CHECK(kartHitWinsOverArena(0.0f, 0.0f));
    CHECK(kartHitWinsOverArena(1.0f, 2.0f)); // no arena hit on the sweep
}

TEST_CASE("takesPartInEntityPhase: a kart must be active and driving")
{
    const HandlingDef h;
    KartState k;
    placeKart(k, h, {0.0f, 0.6f, 0.0f}, 0.0f, 0.0f);
    CHECK(takesPartInEntityPhase(k));
    k.life = LifeState::Wrecked;
    CHECK_FALSE(takesPartInEntityPhase(k));
    k.life = LifeState::Driving;
    k.active = 0;
    CHECK_FALSE(takesPartInEntityPhase(k));
}
} // TEST_SUITE("sim/entity-phase")
