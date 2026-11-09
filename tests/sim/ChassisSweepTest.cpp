// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The chassis arena sweep, phase 3 of the tick (M1 Task 11, ADR-003): our own collide-and-slide against the proving
// grounds' Jolt world. The cases check it against an independent measure of penetration (PhysicsWorld::
// chassisPenetration), against the geometry the arena is known to have (the long wall's face at z = -159, the end wall
// at x = 140), and that no peer's broadphase tree shows in the answer. applyArenaSweep, the phase around it, is tested
// with a scripted ChassisSweeper, so that no Jolt world is involved.
#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"
#include "core/Quat.hpp"
#include "core/Rng.hpp"
#include "core/Vec3.hpp"
#include "sim/Phases.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"
#include "support/MathTestSupport.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <limits>
#include <memory>

using namespace kr::sim;
using namespace kr::sim::proving;
using kr::core::kHalfPi;
using kr::core::kPi;
using kr::core::Quat;
using kr::core::Rng;
using kr::core::ScopedSimFpState;
using kr::core::Vec3;
using kr::test::hasNaN;
using kr::test::kInf;
using kr::test::kNaN;
using kr::test::nearlyEqual;
using kr::test::sameBits;
using kr::test::sameComponents;

namespace {

constexpr float kOneMm = 1.0e-3f;
constexpr float kChassisRadius = 0.45f; // HandlingDef's default, which every world here is built with
constexpr float kChassisHalfLen = 0.55f;

// How many seeded sweeps the heavy cases make. The dense patch and the twin worlds answer thousands of triangle hits
// per query, which the Debug and ASan builds (Jolt included) pay for many times over, so under KR_SANITIZE they make
// fewer.
#ifdef KR_SANITIZE
constexpr int kDenseSweeps = 16, kBumpySweeps = 12, kTwinSweeps = 24;
#else
constexpr int kDenseSweeps = 120, kBumpySweeps = 24, kTwinSweeps = 160;
#endif

// A proving-grounds world and the real sweeper over it.
struct Rig {
    HandlingDef h;
    PhysicsWorld world;
    std::unique_ptr<ChassisSweeper> sweeper;

    explicit Rig(WorldBuildOptions options = {})
        : world(provingGrounds(), h, options), sweeper(makeArenaSweeper(world, h))
    {
    }

    [[nodiscard]] SweepResult sweep(Vec3 from, Quat rot, Vec3 displacement) const
    {
        return sweeper->sweep(from, rot, displacement);
    }

    [[nodiscard]] float rideY() const { return rideHeight(h); }
};

// The one rig for the cases that only ask questions of it, built on first use on the test thread. A sweep keeps no
// state and the world is only queried, so no case can show in another's answer. The world's diagnostics do accumulate
// across cases, though: rawArrivalOrderHash(), ownerThreadViolations() and the sphere cache (the first 8 distinct
// radii). A case that reads one of them needs its own world. The twin world of the broadphase case is the one made
// privately, because it is built differently.
const Rig& sharedRig()
{
    static const Rig rig;
    return rig;
}

Vec3 forwardOf(Quat q)
{
    return kr::core::rotate(q, {0, 0, 1});
}

// The kart's heading for a velocity of (cos a, 0, -sin a): S1's wall approach, `a` degrees off the wall's tangent
// towards the long wall (and the same heading, mirrored, into the end wall's crease).
Quat headingTowardsNegZ(float angleRad)
{
    return yawRotation(kHalfPi + angleRad);
}

// The deepest overlap of the chassis with the arena, back faces included (chassisPenetration leaves them out).
float deepestOverlapWithBackFaces(const PhysicsWorld& world, Quat rot, Vec3 pos)
{
    HitList hits;
    world.collideShape(QueryShape::Chassis, rot, pos, true, hits);
    float deepest = 0.0f;
    for (int i = 0; i < hits.count; ++i) {
        deepest = std::max(deepest, hits.hits[static_cast<size_t>(i)].depth);
    }
    return deepest;
}

bool isDistinctPlanes(const SweepResult& r)
{
    for (int i = 0; i < r.contactCount; ++i) {
        for (int j = i + 1; j < r.contactCount; ++j) {
            if (kr::core::dot(r.contacts[static_cast<size_t>(i)].normal, r.contacts[static_cast<size_t>(j)].normal) >
                0.9995f) {
                return false;
            }
        }
    }
    return true;
}

bool sameResult(const SweepResult& a, const SweepResult& b)
{
    if (!sameBits(a.position, b.position) || a.contactCount != b.contactCount || a.hitOverflow != b.hitOverflow) {
        return false;
    }
    for (int i = 0; i < a.contactCount; ++i) {
        const SweepContact& ca = a.contacts[static_cast<size_t>(i)];
        const SweepContact& cb = b.contacts[static_cast<size_t>(i)];
        if (!sameBits(ca.normal, cb.normal) || ca.body != cb.body || ca.subShape != cb.subShape) {
            return false;
        }
    }
    return true;
}

// A sweeper that answers with a scripted result, and remembers what it was asked.
class ScriptedSweeper final : public ChassisSweeper {
  public:
    SweepResult answer;
    mutable Vec3 askedFrom, askedDisplacement;
    mutable Quat askedRotation;
    mutable int calls = 0;

    [[nodiscard]] SweepResult sweep(Vec3 from, Quat rotation, Vec3 displacement) const override
    {
        askedFrom = from;
        askedRotation = rotation;
        askedDisplacement = displacement;
        ++calls;
        return answer;
    }
};

SweepResult wallAnswer(Vec3 position, Vec3 normal)
{
    SweepResult r;
    r.position = position;
    r.contacts[0].normal = normal;
    r.contactCount = 1;
    return r;
}

} // namespace

TEST_SUITE("sim/kart-sweep") {
TEST_CASE("sweep: free motion is exactly start plus displacement, with no contacts")
{
    const ScopedSimFpState fpState;
    const Rig& rig = sharedRig();
    Rng rng(0x6672'6565ULL, 1);
    for (int i = 0; i < 40; ++i) {
        const Vec3 from{kOpenX + (rng.nextFloat01() - 0.5f) * 20.0f, rig.rideY() + 0.5f * rng.nextFloat01(),
                        (rng.nextFloat01() - 0.5f) * 20.0f};
        const Quat rot = yawRotation(rng.nextFloat01() * kr::core::kTwoPi);
        const Vec3 displacement{(rng.nextFloat01() - 0.5f) * 0.8f, 0.0f, (rng.nextFloat01() - 0.5f) * 0.8f};
        const SweepResult r = rig.sweep(from, rot, displacement);
        INFO("sweep " << i);
        CHECK(sameBits(r.position, from + displacement));
        CHECK(r.contactCount == 0);
        CHECK(r.hitOverflow == 0);
    }
}

TEST_CASE("sweep: a tick at 25 m/s, 30 degrees into the long wall, stops a skin short and slides along it")
{
    const ScopedSimFpState fpState;
    const Rig& rig = sharedRig();
    const Quat rot = headingTowardsNegZ(kPi / 6.0f);
    const Vec3 fwd = forwardOf(rot); // (cos 30, 0, -sin 30)
    // The nose is the part of the chassis nearest the wall: its sphere's centre is half a chassis ahead of the centre.
    const float noseReach = kChassisHalfLen * -fwd.z;
    const Vec3 from{60.0f, rig.rideY(), kWallFaceZ + kChassisRadius + noseReach + 0.05f};
    const Vec3 displacement = fwd * (25.0f * kDt);
    REQUIRE(from.z + displacement.z < kWallFaceZ + kChassisRadius + noseReach); // the move alone would go through

    const SweepResult r = rig.sweep(from, rot, displacement);

    CHECK(rig.world.chassisPenetration(rot, r.position) <= kOneMm);
    REQUIRE(r.contactCount == 1);
    CHECK(nearlyEqual(r.contacts[0].normal, Vec3{0, 0, 1}, kOneMm));
    CHECK(r.position.z >= kWallFaceZ + kChassisRadius - kOneMm);
    // Stopped by the wall, not pushed out of it afterwards: the nose rests the skin (1 cm) from the face.
    const float gap = r.position.z - noseReach - kChassisRadius - kWallFaceZ;
    CHECK(nearlyEqual(gap, 0.01f, 0.002f));
    // The wall takes no tangential friction: the whole of the move along it is kept.
    CHECK(nearlyEqual(r.position.x - from.x, displacement.x, 0.002f));
    CHECK(r.position.y == from.y);
}

TEST_CASE("sweep: a kart that starts 5 cm inside the long wall is pushed back out")
{
    const ScopedSimFpState fpState;
    const Rig& rig = sharedRig();
    for (const float yaw : {0.0f, kHalfPi, kPi / 6.0f, 2.5f}) {
        const Quat rot = yawRotation(yaw);
        const Vec3 fwd = forwardOf(rot);
        // The chassis reaches (radius + half length x |forward.z|) from its centre towards the wall.
        const float reach = kChassisRadius + kChassisHalfLen * std::fabs(fwd.z);
        const Vec3 from{40.0f, rig.rideY(), kWallFaceZ + reach - 0.05f};
        REQUIRE(rig.world.chassisPenetration(rot, from) > 0.04f);
        for (const Vec3 displacement : {Vec3{}, Vec3{0.3f, 0.0f, 0.0f}}) {
            const SweepResult r = rig.sweep(from, rot, displacement);
            INFO("yaw " << yaw << " displacement " << displacement.x);
            CHECK(rig.world.chassisPenetration(rot, r.position) <= kOneMm);
            CHECK(r.contactCount == 1);
            CHECK(nearlyEqual(r.contacts[0].normal, Vec3{0, 0, 1}, kOneMm));
            CHECK(nearlyEqual(r.position.z, from.z + 0.05f, 0.002f));
            CHECK(nearlyEqual(r.position.x, from.x + displacement.x, 0.001f));
        }
    }
}

TEST_CASE("sweep: a move into the inside corner ends beyond neither wall, at any heading")
{
    const ScopedSimFpState fpState;
    const Rig& rig = sharedRig();
    // Clear of both walls at every heading: the chassis reaches at most 1 m from its centre along either axis.
    const Vec3 from{kCornerX - 1.5f, rig.rideY(), kWallFaceZ + 1.5f};
    const Vec3 intoCrease = kr::core::normalized(Vec3{1.0f, 0.0f, -1.0f}) * 1.2f;
    bool bothWalls = false;
    for (int i = 0; i < 12; ++i) {
        const Quat rot = yawRotation(static_cast<float>(i) * kPi / 6.0f);
        REQUIRE(rig.world.chassisPenetration(rot, from) == 0.0f);
        const SweepResult r = rig.sweep(from, rot, intoCrease);
        INFO("heading " << i * 30 << " degrees");
        CHECK(rig.world.chassisPenetration(rot, r.position) <= kOneMm);
        CHECK(r.position.x <= kCornerX - kChassisRadius + kOneMm);
        CHECK(r.position.z >= kWallFaceZ + kChassisRadius - kOneMm);
        CHECK(!hasNaN(r.position));
        CHECK(isDistinctPlanes(r));
        if (r.contactCount == 2) {
            // The two walls, in the order they were met.
            const Vec3 a = r.contacts[0].normal;
            const Vec3 b = r.contacts[1].normal;
            const bool endWallAndLongWall =
                nearlyEqual(a, Vec3{-1, 0, 0}, kOneMm) && nearlyEqual(b, Vec3{0, 0, 1}, kOneMm);
            const bool longWallAndEndWall =
                nearlyEqual(a, Vec3{0, 0, 1}, kOneMm) && nearlyEqual(b, Vec3{-1, 0, 0}, kOneMm);
            CHECK((endWallAndLongWall || longWallAndEndWall));
            bothWalls = true;
        }
    }
    CHECK(bothWalls);
}

TEST_CASE("sweep: a kart sunk 3 cm into the floor and both corner walls needs all three recovery passes")
{
    const ScopedSimFpState fpState;
    const Rig& rig = sharedRig();
    // Three equally deep planes, each found by its own pass: the floor, the end wall and the long wall.
    const Quat rot = yawRotation(0.0f);
    const Vec3 from{kCornerX - kChassisRadius + 0.03f, kChassisRadius - 0.03f,
                    kWallFaceZ + kChassisRadius + kChassisHalfLen - 0.03f};
    REQUIRE(rig.world.chassisPenetration(rot, from) > 0.025f);
    const SweepResult r = rig.sweep(from, rot, {});
    CHECK(rig.world.chassisPenetration(rot, r.position) <= kOneMm);
    CHECK(r.contactCount == 3);
    CHECK(isDistinctPlanes(r));
}

TEST_CASE("sweep: a move into the floor, long wall and end wall at once uses all three casts")
{
    const ScopedSimFpState fpState;
    const Rig& rig = sharedRig();
    // Each cast meets one more face on the way into the apex: floor, then long wall, then end wall (in whatever order
    // they come), so a sweep of only two casts would stop short of the third face and report two contacts.
    const Quat rot = yawRotation(0.0f);
    const Vec3 from{kCornerX - kChassisRadius - 0.3f, kChassisRadius + 0.2f,
                    kWallFaceZ + kChassisRadius + kChassisHalfLen + 0.3f};
    REQUIRE(rig.world.chassisPenetration(rot, from) == 0.0f);
    const SweepResult r = rig.sweep(from, rot, {0.6f, -0.5f, -0.6f});
    CHECK(r.contactCount == 3);
    CHECK(rig.world.chassisPenetration(rot, r.position) <= kOneMm);
    // In the apex, within the skin (1 cm, and a little more for the move's angle) of all three faces.
    CHECK(r.position.x >= kCornerX - kChassisRadius - 0.02f);
    CHECK(r.position.y <= kChassisRadius + 0.02f);
    CHECK(r.position.z <= kWallFaceZ + kChassisRadius + kChassisHalfLen + 0.02f);
}

TEST_CASE("sweep: the floor and the foot of the 15 degree ramp, whose normals agree to 0.966, are two contacts")
{
    const ScopedSimFpState fpState;
    const Rig& rig = sharedRig();
    // Down onto the floor, then along it into the ramp's foot: the ramp's plane is 15 degrees off the floor's, which is
    // far outside the 0.9995 that makes two contacts one plane. Merging them would also stop the slide from being
    // flattened onto the ramp.
    const Quat rot = yawRotation(0.0f);
    const Vec3 from{kRampX0 - 0.8f, kChassisRadius + 0.2f, kRampZ[0]};
    REQUIRE(rig.world.chassisPenetration(rot, from) == 0.0f);
    const SweepResult r = rig.sweep(from, rot, {0.8f, -0.5f, 0.0f});
    REQUIRE(r.contactCount == 2);
    const Vec3 up{0, 1, 0};
    const Vec3 rampNormal{-0.2588190f, 0.9659258f, 0}; // sin and cos of 15 degrees
    const bool floorThenRamp =
        nearlyEqual(r.contacts[0].normal, up, 2 * kOneMm) && nearlyEqual(r.contacts[1].normal, rampNormal, 2 * kOneMm);
    const bool rampThenFloor =
        nearlyEqual(r.contacts[0].normal, rampNormal, 2 * kOneMm) && nearlyEqual(r.contacts[1].normal, up, 2 * kOneMm);
    CHECK((floorThenRamp || rampThenFloor));
    CHECK(rig.world.chassisPenetration(rot, r.position) <= kOneMm);
}

TEST_CASE("sweep: zero displacement leaves a free kart's position unchanged and never gives NaN")
{
    const ScopedSimFpState fpState;
    const Rig& rig = sharedRig();
    for (const float yaw : {0.0f, 0.7f, 2.0f}) {
        const Quat rot = yawRotation(yaw);
        const Vec3 from{kOpenX, rig.rideY(), 3.0f};
        const SweepResult r = rig.sweep(from, rot, {});
        CHECK(sameBits(r.position, from));
        CHECK(r.contactCount == 0);
        CHECK(!hasNaN(r.position));
    }
    // And one resting against the wall, where it only touches: still unchanged.
    const Quat rot = yawRotation(0.0f);
    const Vec3 touching{40.0f, rig.rideY(), kWallFaceZ + kChassisRadius + kChassisHalfLen};
    const SweepResult r = rig.sweep(touching, rot, {});
    CHECK(!hasNaN(r.position));
    CHECK(nearlyEqual(r.position, touching, kOneMm));
}

TEST_CASE("sweep: a displacement that is NaN or infinite is dropped, not spread into the position")
{
    const ScopedSimFpState fpState;
    const Rig& rig = sharedRig();
    const Quat rot = yawRotation(0.3f);
    const Vec3 from{kOpenX, rig.rideY(), 0.0f};
    for (const Vec3 displacement : {Vec3{kNaN, 0, 0}, Vec3{0, 0, kInf}, Vec3{0, -kInf, 0}, Vec3{kNaN, kNaN, kNaN}}) {
        const SweepResult r = rig.sweep(from, rot, displacement);
        CHECK(sameBits(r.position, from));
        CHECK(r.contactCount == 0);
    }
}

TEST_CASE("sweep: the same wall met again, by a cast and then by recovery, is one contact")
{
    const ScopedSimFpState fpState;
    const Rig& rig = sharedRig();
    // 5 mm into the flat floor and moving down and forward: the cast meets the floor at fraction 0 and stops dead, the
    // slide along it is free, and recovery then finds the same floor 5 mm deep, which is the same plane.
    const Quat rot = yawRotation(0.4f);
    const Vec3 from{kOpenX, kChassisRadius - 0.005f, 0.0f};
    const SweepResult r = rig.sweep(from, rot, {0.1f, -0.02f, 0.1f});
    REQUIRE(r.contactCount >= 1);
    CHECK(r.contactCount == 1);
    CHECK(nearlyEqual(r.contacts[0].normal, Vec3{0, 1, 0}, kOneMm));
    CHECK(rig.world.chassisPenetration(rot, r.position) <= kOneMm);
}

TEST_CASE("sweep: a dense patch gives at most 8 contacts, each a different plane")
{
    const ScopedSimFpState fpState;
    const Rig& rig = sharedRig();
    // The dense patch's shared corner with the chassis sunk 2 cm, where PhysicsWorld's overlap cap bites, and then a
    // seeded scatter over the whole patch.
    const Vec3 centre{kDenseX0 + 0.5f * kDenseSize, kChassisRadius - 0.02f, kDenseZ0 + 0.5f * kDenseSize};
    const SweepResult sunk = rig.sweep(centre, yawRotation(0.0f), {});
    CHECK(sunk.contactCount >= 1);
    CHECK(sunk.hitOverflow > 0); // the cap of 48 hits per query did bite, and the sweep counted what it dropped
    CHECK(sunk.contactCount <= kMaxSweepContacts);
    CHECK(isDistinctPlanes(sunk));
    CHECK(rig.world.chassisPenetration(yawRotation(0.0f), sunk.position) <= kOneMm);

    Rng rng(0x6465'6e73'65ULL, 5);
    int fullest = 0;
    for (int i = 0; i < kDenseSweeps; ++i) {
        const Vec3 from{kDenseX0 + 1.0f + 2.0f * rng.nextFloat01(), kChassisRadius - 0.03f + 0.03f * rng.nextFloat01(),
                        kDenseZ0 + 1.0f + 2.0f * rng.nextFloat01()};
        const Quat rot = yawRotation(rng.nextFloat01() * kr::core::kTwoPi);
        const Vec3 displacement{(rng.nextFloat01() - 0.5f) * 0.6f, (rng.nextFloat01() - 0.7f) * 0.1f,
                                (rng.nextFloat01() - 0.5f) * 0.6f};
        const SweepResult r = rig.sweep(from, rot, displacement);
        INFO("sweep " << i);
        CHECK(r.contactCount <= kMaxSweepContacts);
        CHECK(isDistinctPlanes(r));
        CHECK(!hasNaN(r.position));
        fullest = std::max(fullest, r.contactCount);
    }
    CHECK(fullest >= 2); // the scatter does meet more than one plane, so the checks above are not vacuous
}

TEST_CASE("sweep: a tie between two equally deep overlaps goes to the lower body, as in S1")
{
    const ScopedSimFpState fpState;
    const Rig& rig = sharedRig();
    // Over the seam between two of the 1 m tiles, sunk 1 cm into both. The overlap list holds the two bodies by
    // (body, subShape); the recovery must take the first of equal depth, which is the lower body's, not the last.
    const Quat rot = yawRotation(0.0f);
    const Vec3 from{kStripX0 + 10.0f, kChassisRadius - 0.04f, 0.5f * (kTileZ0 + kTileZ1)};
    HitList overlaps;
    rig.world.collideShape(QueryShape::Chassis, rot, from, true, overlaps);
    REQUIRE(overlaps.count >= 2);
    const QueryHit* expected = nullptr;
    int atMaxDepth = 0;
    for (int i = 0; i < overlaps.count; ++i) {
        const QueryHit& hit = overlaps.hits[static_cast<size_t>(i)];
        if (expected == nullptr || hit.depth > expected->depth) {
            expected = &hit;
            atMaxDepth = 1;
        } else if (hit.depth == expected->depth) {
            ++atMaxDepth;
        }
    }
    INFO("hits " << overlaps.count << ", tied at the maximum depth " << atMaxDepth);
    REQUIRE(atMaxDepth >= 2); // the case really is a tie
    const SweepResult r = rig.sweep(from, rot, {});
    REQUIRE(r.contactCount >= 1);
    CHECK(r.contacts[0].body == expected->body);
    CHECK(r.contacts[0].subShape == expected->subShape);
}

TEST_CASE("sweep: a graze of the wall stops short by at most skin / 0.1, not skin / cos")
{
    const ScopedSimFpState fpState;
    const Rig& rig = sharedRig();
    // 3 degrees into the long wall, so cos(incidence) is about 0.05, below the 0.1 floor: the kart stops 0.1 m short
    // along its move, which leaves 5 mm to the wall instead of the 10 mm a full skin would. The yaw 0 heading puts a
    // nose end 0.55 m either side of the centre.
    const float angle = 3.0f * kPi / 180.0f;
    const Quat rot = headingTowardsNegZ(angle);
    const Vec3 fwd = forwardOf(rot);
    const float noseReach = kChassisHalfLen * -fwd.z;
    const Vec3 from{60.0f, rig.rideY(), kWallFaceZ + kChassisRadius + noseReach + 0.02f};
    const SweepResult r = rig.sweep(from, rot, fwd * (25.0f * kDt));
    REQUIRE(r.contactCount == 1);
    const float gap = r.position.z - noseReach - kChassisRadius - kWallFaceZ;
    CHECK(nearlyEqual(gap, 0.0054f, 0.001f));
    CHECK(rig.world.chassisPenetration(rot, r.position) == 0.0f);
}

TEST_CASE("sweep: back faces count, so a one-sided mesh wall stops a kart coming from behind it")
{
    const ScopedSimFpState fpState;
    const Rig& rig = sharedRig();
    // The mesh wall at z = -239 faces +z and has no volume. From behind, only its back faces can be met.
    const Quat rot = yawRotation(0.0f);
    const float behind = kMeshWallFaceZ - kChassisRadius - kChassisHalfLen; // the centre of a kart just touching it
    {
        // A cast from 0.3 m behind it, 3 m on through it: too far for overlap recovery to put right afterwards, so only
        // the cast's own back-face hit can stop it.
        const Vec3 from{60.0f, 1.0f, behind - 0.3f};
        const SweepResult r = rig.sweep(from, rot, {0.0f, 0.0f, 3.0f});
        REQUIRE(r.contactCount >= 1);
        CHECK(nearlyEqual(r.contacts[0].normal, Vec3{0, 0, -1}, kOneMm));
        CHECK(r.position.z <= behind + kOneMm);
        CHECK(deepestOverlapWithBackFaces(rig.world, rot, r.position) <= kOneMm);
    }
    {
        // An overlap that starts 10 cm into it from behind is pushed back out behind it.
        const Vec3 from{60.0f, 1.0f, behind + 0.1f};
        REQUIRE(deepestOverlapWithBackFaces(rig.world, rot, from) > 0.05f);
        const SweepResult r = rig.sweep(from, rot, {});
        CHECK(deepestOverlapWithBackFaces(rig.world, rot, r.position) <= kOneMm);
        CHECK(nearlyEqual(r.position.z, behind, 0.002f));
    }
}

TEST_CASE(
    "sweep: motion left after the last cast is dropped, so a chassis sunk in the bumpy patch is held, not carried")
{
    const ScopedSimFpState fpState;
    const Rig& rig = sharedRig();
    // Sunk 1 cm in the dense patch's +-1.5 cm bumps, nearly every cast is blocked by a bump at fraction 0 and the
    // clipped remainder slides into the next one, so 3 casts end with most of the move still unswept. S1 drops it:
    // the kart never moves unswept. (The chassis rides 15 cm above the ground in play; this is the stress case.)
    Rng rng(0x6275'6d70ULL, 3);
    int held = 0;
    for (int i = 0; i < kBumpySweeps; ++i) {
        const Vec3 from{kDenseX0 + 1.0f + 2.0f * rng.nextFloat01(), kChassisRadius - 0.01f,
                        kDenseZ0 + 1.0f + 2.0f * rng.nextFloat01()};
        const Quat rot = yawRotation(rng.nextFloat01() * kr::core::kTwoPi);
        const SweepResult r = rig.sweep(from, rot, {0.4f, 0.0f, 0.0f});
        const Vec3 moved = r.position - from;
        INFO("sweep " << i);
        CHECK(!hasNaN(r.position));
        CHECK(r.contactCount >= 1);
        held += std::sqrt(moved.x * moved.x + moved.z * moved.z) < 0.05f ? 1 : 0;
    }
    CHECK(held * 4 >= kBumpySweeps * 3); // at least three quarters of them
}

TEST_CASE("sweep: a battery of moves at the walls never ends in more than 1 mm of penetration")
{
    const ScopedSimFpState fpState;
    const Rig& rig = sharedRig();
    Rng rng(0x7761'6c6cULL, 9);
    int stopped = 0;
    for (int i = 0; i < 200; ++i) {
        const Quat rot = yawRotation(rng.nextFloat01() * kr::core::kTwoPi);
        // Clear of the long wall (z = -159) to start with, and moving up to 25 m/s at it from any side.
        const Vec3 from{20.0f + 100.0f * rng.nextFloat01(), rig.rideY() + 0.2f * rng.nextFloat01(),
                        kWallFaceZ + 1.05f + 0.5f * rng.nextFloat01()};
        const float angle = kPi * (0.1f + 0.8f * rng.nextFloat01());
        const Vec3 displacement = Vec3{std::cos(angle), 0.0f, -std::sin(angle)} * (25.0f * kDt);
        REQUIRE(rig.world.chassisPenetration(rot, from) == 0.0f);
        const SweepResult r = rig.sweep(from, rot, displacement);
        INFO("sweep " << i);
        CHECK(rig.world.chassisPenetration(rot, r.position) <= kOneMm);
        CHECK(r.position.z >= kWallFaceZ + kChassisRadius - kOneMm);
        stopped += r.contactCount > 0 ? 1 : 0;
    }
    CHECK(stopped > 20); // many of the moves really did meet the wall
}

TEST_CASE("sweep: a move the wall blocks ends a skin short of it, never inside it, at any heading")
{
    const ScopedSimFpState fpState;
    const Rig& rig = sharedRig();
    // The same moves as the battery above, read for where the kart is left and not only for how deep it is. Overlap
    // recovery pushes a kart that a negative skin left inside the wall back out to the face, so "not inside by more
    // than 1 mm" cannot see the skin: it passes with kSkin below zero. The 1 cm of clear wall that a blocked move keeps
    // does show that the cast stopped the kart, and not the recovery.
    constexpr float kSkinM = 0.01f; // ChassisSweep.cpp's kSkin
    Rng rng(0x736b'696eULL, 2);
    int blocked = 0;
    for (int i = 0; i < 200; ++i) {
        const Quat rot = yawRotation(rng.nextFloat01() * kr::core::kTwoPi);
        const Vec3 from{20.0f + 100.0f * rng.nextFloat01(), rig.rideY() + 0.2f * rng.nextFloat01(),
                        kWallFaceZ + 1.05f + 0.5f * rng.nextFloat01()};
        const float angle = kPi * (0.1f + 0.8f * rng.nextFloat01());
        const Vec3 displacement = Vec3{std::cos(angle), 0.0f, -std::sin(angle)} * (25.0f * kDt);
        const SweepResult r = rig.sweep(from, rot, displacement);
        INFO("sweep " << i);
        CHECK(rig.world.chassisPenetration(rot, r.position) <= kOneMm);
        if (r.contactCount == 0) {
            continue; // the move never reached the wall
        }
        ++blocked;
        // The chassis reaches (radius + half length x |forward.z|) from its centre towards the wall.
        const float reach = kChassisRadius + kChassisHalfLen * std::fabs(forwardOf(rot).z);
        CHECK(nearlyEqual(r.position.z - reach - kWallFaceZ, kSkinM, 0.002f));
    }
    CHECK(blocked > 20);
}

TEST_CASE("sweep: the answer does not depend on the broadphase tree")
{
    const ScopedSimFpState fpState;
    const Rig& ordinary = sharedRig();
    const Rig perturbed(WorldBuildOptions{.perturbBroadPhase = true});
    Rng rng(0x7472'6565ULL, 11);
    const std::array<Vec3, 4> sites = {Vec3{kCornerX - 1.5f, 0.6f, kWallFaceZ + 1.5f},
                                       Vec3{kDenseX0 + 2.0f, 0.42f, kDenseZ0 + 2.0f},
                                       Vec3{40.0f, 0.6f, kWallFaceZ + 1.2f}, Vec3{kStripX0 + 10.0f, 0.42f, 60.0f}};
    int withContacts = 0;
    for (int i = 0; i < kTwinSweeps; ++i) {
        const Vec3 site = sites[static_cast<size_t>(i) % sites.size()];
        const Vec3 from = site + Vec3{(rng.nextFloat01() - 0.5f), 0.0f, (rng.nextFloat01() - 0.5f)};
        const Quat rot = yawRotation(rng.nextFloat01() * kr::core::kTwoPi);
        const Vec3 displacement{(rng.nextFloat01() - 0.5f) * 0.8f, (rng.nextFloat01() - 0.6f) * 0.1f,
                                (rng.nextFloat01() - 0.7f) * 0.8f};
        const SweepResult a = ordinary.sweep(from, rot, displacement);
        const SweepResult b = perturbed.sweep(from, rot, displacement);
        INFO("sweep " << i);
        CHECK(sameResult(a, b));
        withContacts += a.contactCount > 0 ? 1 : 0;
    }
    CHECK(withContacts * 4 > kTwinSweeps); // over a quarter of them met something
}

TEST_CASE("sweep: the same question twice gives the same bits (no state between calls)")
{
    const ScopedSimFpState fpState;
    const Rig& rig = sharedRig();
    const Quat rot = headingTowardsNegZ(kPi / 6.0f);
    const Vec3 from{60.0f, rig.rideY(), kWallFaceZ + 0.9f};
    const Vec3 displacement = forwardOf(rot) * (25.0f * kDt);
    const SweepResult first = rig.sweep(from, rot, displacement);
    // Another kart's sweep in between must not matter.
    (void)rig.sweep({kCornerX - 1.5f, 0.6f, kWallFaceZ + 1.5f}, rot, {1.0f, 0.0f, -1.0f});
    const SweepResult second = rig.sweep(from, rot, displacement);
    CHECK(sameResult(first, second));
}

TEST_CASE("applyArenaSweep: sweeps from startPosition, not from the kart's position, and takes the result")
{
    const ScopedSimFpState fpState;
    const HandlingDef h;
    ScriptedSweeper sweeper;
    sweeper.answer.position = {1.5f, 0.6f, -2.5f};
    KartState kart;
    placeKart(kart, h, {50.0f, 9.0f, 50.0f}, 0.0f, 0.0f);
    KartScratch scratch;
    scratch.startPosition = {1.0f, 0.6f, -2.0f};
    scratch.displacement = {0.5f, 0.0f, -0.5f};
    StepDiagnostics diag;

    applyArenaSweep(sweeper, h, kart, scratch, diag);

    CHECK(sweeper.calls == 1);
    CHECK(sweeper.askedFrom == scratch.startPosition);
    CHECK(sweeper.askedDisplacement == scratch.displacement);
    CHECK(sameComponents(sweeper.askedRotation, kart.orientation));
    CHECK(kart.position == Vec3{1.5f, 0.6f, -2.5f});
}

TEST_CASE("applyArenaSweep: a wall contact takes the impact response, and wallTicks counts consecutive ticks")
{
    const ScopedSimFpState fpState;
    const HandlingDef h;
    ScriptedSweeper sweeper;
    sweeper.answer = wallAnswer({10.0f, 0.6f, -158.0f}, {0, 0, 1});
    KartState kart;
    placeKart(kart, h, {10.0f, 0.6f, -157.9f}, 0.0f, 0.0f);
    KartScratch scratch;
    scratch.startPosition = kart.position;
    StepDiagnostics diag;

    for (uint16_t tick = 1; tick <= 3; ++tick) {
        kart.flags = static_cast<uint8_t>(kart.flags & ~(kWallContact | kChassisGround));
        kart.velocity = {21.65f, 0.0f, -12.5f};
        applyArenaSweep(sweeper, h, kart, scratch, diag);
        CHECK((kart.flags & kWallContact) != 0);
        CHECK(kart.wallTicks == tick);
        // respondToArenaContacts(..., impactResponse = true): the same numbers as its own test: 12.5 m/s in, so the
        // normal part goes, the rest loses 10%, and the push away from the wall is 1.875 m/s.
        CHECK(nearlyEqual(kart.velocity, Vec3{19.485f, 0, 1.875f}, 1e-4f));
    }

    // A tick with no contact resets the count.
    sweeper.answer = SweepResult{};
    sweeper.answer.position = kart.position;
    kart.flags = static_cast<uint8_t>(kart.flags & ~(kWallContact | kChassisGround));
    applyArenaSweep(sweeper, h, kart, scratch, diag);
    CHECK((kart.flags & kWallContact) == 0);
    CHECK(kart.wallTicks == 0);
}

TEST_CASE("applyArenaSweep: a floor contact is not a wall, so it does not count towards wallTicks")
{
    const ScopedSimFpState fpState;
    const HandlingDef h;
    ScriptedSweeper sweeper;
    sweeper.answer = wallAnswer({0.0f, 0.6f, 0.0f}, {0, 1, 0});
    KartState kart;
    placeKart(kart, h, {0.0f, 0.6f, 0.0f}, 0.0f, 0.0f);
    kart.flags = 0;
    kart.wallTicks = 4;
    kart.velocity = {5.0f, -3.0f, 0.0f};
    KartScratch scratch;
    scratch.startPosition = kart.position;
    StepDiagnostics diag;

    applyArenaSweep(sweeper, h, kart, scratch, diag);

    CHECK((kart.flags & kChassisGround) != 0);
    CHECK((kart.flags & kWallContact) == 0);
    CHECK(kart.wallTicks == 0);
}

TEST_CASE("applyArenaSweep: wallTicks saturates at 65535 instead of wrapping to 0")
{
    const ScopedSimFpState fpState;
    const HandlingDef h;
    ScriptedSweeper sweeper;
    sweeper.answer = wallAnswer({0.0f, 0.6f, 0.0f}, {0, 0, 1});
    KartState kart;
    placeKart(kart, h, {0.0f, 0.6f, 0.0f}, 0.0f, 0.0f);
    kart.flags = 0;
    kart.velocity = {0.0f, 0.0f, -2.0f};
    kart.wallTicks = 65534;
    KartScratch scratch;
    scratch.startPosition = kart.position;
    StepDiagnostics diag;

    applyArenaSweep(sweeper, h, kart, scratch, diag);
    CHECK(kart.wallTicks == 65535);
    kart.flags = 0;
    kart.velocity = {0.0f, 0.0f, -2.0f};
    applyArenaSweep(sweeper, h, kart, scratch, diag);
    CHECK(kart.wallTicks == 65535);
}

TEST_CASE("applyArenaSweep: the sweep's overflow count is added to the step's diagnostics")
{
    const ScopedSimFpState fpState;
    const HandlingDef h;
    ScriptedSweeper sweeper;
    sweeper.answer.position = {0.0f, 0.6f, 0.0f};
    sweeper.answer.hitOverflow = 5;
    KartState kart;
    placeKart(kart, h, {0.0f, 0.6f, 0.0f}, 0.0f, 0.0f);
    KartScratch scratch;
    scratch.startPosition = kart.position;
    StepDiagnostics diag;
    diag.hitOverflow = 2;

    applyArenaSweep(sweeper, h, kart, scratch, diag);
    CHECK(diag.hitOverflow == 7);
    applyArenaSweep(sweeper, h, kart, scratch, diag);
    CHECK(diag.hitOverflow == 12);
}

TEST_CASE("applyArenaSweep: the real sweeper takes a kart into the long wall and out slower, and still")
{
    const ScopedSimFpState fpState;
    const Rig& rig = sharedRig();
    KartState kart;
    const Quat rot = headingTowardsNegZ(kPi / 6.0f);
    placeKart(kart, rig.h, {60.0f, rig.rideY(), kWallFaceZ + 0.9f}, kHalfPi + kPi / 6.0f, 25.0f);
    kart.flags = 0;
    KartScratch scratch;
    scratch.startPosition = kart.position;
    scratch.displacement = kart.velocity * kDt;
    StepDiagnostics diag;
    const float speedBefore = kr::core::length(kart.velocity);
    REQUIRE(sameComponents(kart.orientation, rot));

    applyArenaSweep(*rig.sweeper, rig.h, kart, scratch, diag);

    CHECK(rig.world.chassisPenetration(kart.orientation, kart.position) <= kOneMm);
    CHECK((kart.flags & kWallContact) != 0);
    CHECK(kart.wallTicks == 1);
    CHECK(kr::core::length(kart.velocity) < speedBefore); // the wall's penalty
    CHECK(kart.velocity.z > 0.0f);                        // and its push away from the wall
    CHECK(diag.hitOverflow == 0);
}
} // TEST_SUITE("sim/kart-sweep")
