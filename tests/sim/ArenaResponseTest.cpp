// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The velocity response to a chassis sweep's arena contacts (Task 3, S1's respondToContacts): sliding along walls and
// floors, and the impact response a wall adds when asked. The cases build the sweep's result by hand, so no Jolt
// world is involved.
#include "core/FpEnv.hpp"
#include "core/Vec3.hpp"
#include "sim/Phases.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "support/MathTestSupport.hpp"

#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <initializer_list>

using namespace kr::sim;
using kr::core::ScopedSimFpState;
using kr::core::Vec3;
using kr::test::hasNaN;
using kr::test::nearlyEqual;
using kr::test::sameBits;

namespace {

// A sweep result with these contact normals, in this order.
SweepResult sweepOf(std::initializer_list<Vec3> normals)
{
    SweepResult sweep;
    for (const Vec3& n : normals) {
        sweep.contacts[static_cast<size_t>(sweep.contactCount++)].normal = n;
    }
    return sweep;
}

KartState kartMoving(const HandlingDef& h, Vec3 velocity)
{
    KartState k;
    placeKart(k, h, {0, 0.6f, 0}, 0.0f, 0.0f);
    k.velocity = velocity;
    return k;
}

constexpr uint8_t kBits = kWallContact | kChassisGround;

} // namespace

TEST_SUITE("sim/geometry") {
TEST_CASE("respondToArenaContacts: a wall with the impact response removes the normal part, then penalises and pushes")
{
    const ScopedSimFpState fpState;
    const HandlingDef h;
    KartState k = kartMoving(h, {21.65f, 0, -12.5f});
    respondToArenaContacts(h, k, sweepOf({{0, 0, 1}}), true);
    // The normal part (z) is removed, the rest is scaled by 1 - 0.10 x min(1, 12.5 / 10) = 0.9, and then
    // min(2, 0.15 x 12.5) = 1.875 m/s is added along the wall's horizontal normal, +Z.
    CHECK(nearlyEqual(k.velocity, Vec3{19.485f, 0, 1.875f}, 1e-4f));
    CHECK((k.flags & kWallContact) != 0);
    CHECK((k.flags & kChassisGround) == 0);
}

TEST_CASE("respondToArenaContacts: without the impact response, only the normal part is removed")
{
    const ScopedSimFpState fpState;
    const HandlingDef h;
    KartState k = kartMoving(h, {21.65f, 0, -12.5f});
    respondToArenaContacts(h, k, sweepOf({{0, 0, 1}}), false);
    CHECK(k.velocity == Vec3{21.65f, 0, 0});
    CHECK((k.flags & kWallContact) != 0);
}

TEST_CASE("respondToArenaContacts: a floor sets kChassisGround and takes no penalty and no push")
{
    const ScopedSimFpState fpState;
    const HandlingDef h;
    KartState k = kartMoving(h, {10, -3, 4});
    respondToArenaContacts(h, k, sweepOf({{0, 1, 0}}), true);
    CHECK(k.velocity == Vec3{10, 0, 4});
    CHECK((k.flags & kChassisGround) != 0);
    CHECK((k.flags & kWallContact) == 0);
}

TEST_CASE("respondToArenaContacts: a ceiling sets kChassisGround as well, being a surface that is not a wall")
{
    const ScopedSimFpState fpState;
    const HandlingDef h;
    // A kart driving up into an underside, such as the proving grounds' bridge slab: the normal (0, -1, 0) is no wall,
    // so the contact takes the floor's branch, which is S1's rule for any non-wall surface. The flag keeps its name,
    // and a test pins it because nothing reads it yet.
    KartState k = kartMoving(h, {0, 3, 0});
    respondToArenaContacts(h, k, sweepOf({{0, -1, 0}}), true);
    CHECK(k.velocity == Vec3{0, 0, 0});
    CHECK((k.flags & kChassisGround) != 0);
    CHECK((k.flags & kWallContact) == 0);
}

TEST_CASE("respondToArenaContacts: the wall-or-floor split is at a normal height of 0.7, and a slope is a floor")
{
    const ScopedSimFpState fpState;
    const HandlingDef h;
    // A ramp's 30 degree face: n.y = 0.866, so a floor.
    KartState ramp = kartMoving(h, {0, -2, 8});
    respondToArenaContacts(h, ramp, sweepOf({{0, 0.866025f, -0.5f}}), true);
    CHECK((ramp.flags & kChassisGround) != 0);
    CHECK((ramp.flags & kWallContact) == 0);
    // A steep face: n.y = 0.6, so a wall.
    KartState steep = kartMoving(h, {0, 0, -8});
    respondToArenaContacts(h, steep, sweepOf({{0, 0.6f, 0.8f}}), true);
    CHECK((steep.flags & kWallContact) != 0);
    CHECK((steep.flags & kChassisGround) == 0);
}

TEST_CASE("respondToArenaContacts: a wall hit of 1 m/s or less takes no penalty and no push")
{
    const ScopedSimFpState fpState;
    const HandlingDef h;
    KartState k = kartMoving(h, {5, 0, -1.0f});
    respondToArenaContacts(h, k, sweepOf({{0, 0, 1}}), true);
    CHECK(k.velocity == Vec3{5, 0, 0});
    CHECK((k.flags & kWallContact) != 0);
    // Just over 1 m/s does: 5 x (1 - 0.1 x 0.101), and 0.15 x 1.01 along +Z.
    KartState harder = kartMoving(h, {5, 0, -1.01f});
    respondToArenaContacts(h, harder, sweepOf({{0, 0, 1}}), true);
    CHECK(nearlyEqual(harder.velocity, Vec3{5.0f * (1.0f - 0.1f * 0.101f), 0, 0.15f * 1.01f}, 1e-5f));
}

TEST_CASE("respondToArenaContacts: the penalty is capped at 10 m/s of impact, and the push at wallPushMax")
{
    const ScopedSimFpState fpState;
    const HandlingDef h;
    KartState k = kartMoving(h, {20, 0, -30});
    respondToArenaContacts(h, k, sweepOf({{0, 0, 1}}), true);
    // 20 x 0.9, and min(2, 0.15 x 30) = 2.
    CHECK(nearlyEqual(k.velocity, Vec3{18.0f, 0, 2.0f}, 1e-5f));
}

TEST_CASE("respondToArenaContacts: a contact the kart is moving away from changes nothing, not even the flags")
{
    const ScopedSimFpState fpState;
    const HandlingDef h;
    KartState k = kartMoving(h, {3, 0, 2});
    k.flags = static_cast<uint8_t>(k.flags | kBumped);
    const KartState before = k;
    respondToArenaContacts(h, k, sweepOf({{0, 0, 1}, {0, 1, 0}}), true);
    CHECK(sameBits(k.velocity, before.velocity));
    CHECK(k.flags == before.flags);
}

TEST_CASE("respondToArenaContacts: no contacts, or a kart at rest, change nothing")
{
    const ScopedSimFpState fpState;
    const HandlingDef h;
    KartState k = kartMoving(h, {3, -1, 2});
    const KartState before = k;
    respondToArenaContacts(h, k, SweepResult{}, true);
    CHECK(sameBits(k.velocity, before.velocity));
    CHECK(k.flags == before.flags);

    KartState still = kartMoving(h, {0, 0, 0});
    const uint8_t flagsBefore = still.flags;
    respondToArenaContacts(h, still, sweepOf({{0, 0, 1}, {1, 0, 0}, {0, 1, 0}}), true);
    CHECK(still.velocity == Vec3{0, 0, 0});
    CHECK(still.flags == flagsBefore);
}

TEST_CASE("respondToArenaContacts: the other flag bits survive, and a wall and a floor together set both flags")
{
    const ScopedSimFpState fpState;
    const HandlingDef h;
    KartState k = kartMoving(h, {0, -4, -6});
    k.flags = static_cast<uint8_t>(k.flags | kBumped);
    const uint8_t others = static_cast<uint8_t>(k.flags & ~kBits);
    respondToArenaContacts(h, k, sweepOf({{0, 1, 0}, {0, 0, 1}}), false);
    CHECK(k.velocity == Vec3{0, 0, 0});
    CHECK((k.flags & kBits) == kBits);
    CHECK((k.flags & ~kBits) == others);
}

TEST_CASE("respondToArenaContacts: contacts apply one after another, in the sweep's order")
{
    const ScopedSimFpState fpState;
    const HandlingDef h;
    // Into an inside corner at 45 degrees, without the impact response: the end result is the same either way round.
    KartState a = kartMoving(h, {-5, 0, -5});
    respondToArenaContacts(h, a, sweepOf({{1, 0, 0}, {0, 0, 1}}), false);
    CHECK(a.velocity == Vec3{0, 0, 0});
    KartState b = kartMoving(h, {-5, 0, -5});
    respondToArenaContacts(h, b, sweepOf({{0, 0, 1}, {1, 0, 0}}), false);
    CHECK(b.velocity == Vec3{0, 0, 0});
    // With it, the second contact sees the speed the first one left, so the order is part of the result, which is
    // why the sweep delivers its contacts in a total order (X first, then Z).
    KartState first = kartMoving(h, {-5, 0, -5});
    respondToArenaContacts(h, first, sweepOf({{1, 0, 0}, {0, 0, 1}}), true);
    // After X: (0, 0, -5) x 0.95, then +0.75 along +X. After Z: x 0.9525 and +0.7125 along +Z.
    CHECK(nearlyEqual(first.velocity, Vec3{0.75f * 0.9525f, 0, 0.7125f}, 1e-5f));
    KartState second = kartMoving(h, {-5, 0, -5});
    respondToArenaContacts(h, second, sweepOf({{0, 0, 1}, {1, 0, 0}}), true);
    // Z first leaves (0.7125, 0, 0.714375): about 2e-3 away.
    CHECK_FALSE(nearlyEqual(first.velocity, second.velocity, 1e-4f));
}

TEST_CASE("respondToArenaContacts: a degenerate normal never produces a NaN")
{
    const ScopedSimFpState fpState;
    const HandlingDef h;
    // A zero normal touches nothing; a purely vertical short one has no horizontal direction to push along.
    KartState k = kartMoving(h, {4, -4, 3});
    respondToArenaContacts(h, k, sweepOf({{0, 0, 0}, {0, 0.5f, 0}}), true);
    CHECK_FALSE(hasNaN(k.velocity));
    // More contacts than the sweep can hold are not read past the array.
    SweepResult bogus = sweepOf({{0, 1, 0}});
    bogus.contactCount = 1000;
    KartState big = kartMoving(h, {0, -1, 0});
    respondToArenaContacts(h, big, bogus, true);
    CHECK_FALSE(hasNaN(big.velocity));
}
} // TEST_SUITE("sim/geometry")
