// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Task 23's three cost levers (ADR-003) on the world's queries, each held to the answer it stands in for:
//  - lever 1, mayTouchBodies: where it says no body is near, the chassis's cast and its overlaps find nothing;
//  - lever 2, the regions: castShape and collideShape served by them are Jolt's own queries, to the bit;
//  - lever 3, castWheelProbe: castShape's answer off flat ground, and its first hit to a few bits on it.
// And whichever way a query is answered depends on nothing but the question and the arena: not on the thread that asks,
// nor on what the world was asked before. The step as a whole is held by the goldens (sim/gates, sim/world) and the
// scenario suites. The bench is SimBenchTest.cpp (suite sim/bench).
#include "core/DetMath.hpp"
#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"
#include "core/Quat.hpp"
#include "core/Rng.hpp"
#include "core/Vec3.hpp"
#include "sim/SimHarness.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

using kr::core::Quat;
using kr::core::Rng;
using kr::core::ScopedSimFpState;
using kr::core::Vec3;
using kr::test::provingGroundsWorld;
using namespace kr::sim;
using namespace kr::sim::proving;

namespace {

// ---- the questions -------------------------------------------------------------------------------------------------

// Boxes of start positions, each over a feature of the proving grounds, from high enough to be clear of it down to
// touching it.
struct Box {
    float x0, x1, y0, y1, z0, z1;
};

constexpr std::array kChassisBoxes = {
    Box{kOpenX - 10.0f, kOpenX + 10.0f, 0.4f, 1.6f, -10.0f, 10.0f},                          // the open floor
    Box{kBridgeX0 + 2.0f, kBridgeX1 - 2.0f, 3.4f, 4.6f, kBridgeZ0 + 0.5f, kBridgeZ1 - 0.5f}, // the deck, to its rails
    Box{kWallX0, kWallX1, 0.6f, 2.0f, kWallFaceZ + 0.2f, kWallFaceZ + 1.5f},                 // the long wall
    Box{kDenseX0, kDenseX0 + kDenseSize, 0.4f, 1.2f, kDenseZ0, kDenseZ0 + kDenseSize},       // the dense patch
    Box{kRampX0 - 2.0f, kRampX0 + 7.0f, 0.4f, 3.0f, kRampZ[1] - 4.0f, kRampZ[1] + 4.0f},     // a ramp
};

// Wheel hardpoints: the sphere's bottom from just over the ground to a metre above it, and the wheel's own spots.
constexpr std::array kWheelBoxes = {
    Box{kOpenX - 20.0f, kOpenX + 20.0f, 0.31f, 1.3f, -20.0f, 20.0f},                          // flat floor
    Box{kBridgeX0 + 1.0f, kBridgeX1 - 1.0f, 3.31f, 4.3f, kBridgeZ0 + 0.2f, kBridgeZ1 - 0.2f}, // deck and rails
    Box{kStripX0, kStripX1, 0.31f, 1.3f, kSeamZ0 - 1.0f, kSeamZ1 + 1.0f},                     // the seam strip
    Box{kDenseX0, kDenseX0 + kDenseSize, 0.31f, 1.0f, kDenseZ0, kDenseZ0 + kDenseSize},       // the dense patch
    Box{kRampX0 - 2.0f, kRampX0 + 7.0f, 0.31f, 3.3f, kRampZ[0] - 4.0f, kRampZ[0] + 4.0f},     // a ramp
    Box{kLedgeX0 - 2.0f, kLedgeX0 + 2.0f, 0.31f, 2.3f, kLedgeZ0, kLedgeZ1},                   // the ledge's edge
};

// Lever 2's differential: every kind of ground and wall a chassis query meets on the proving grounds.
constexpr std::array kJoltOracleBoxes = {
    Box{kOpenX - 10.0f, kOpenX + 10.0f, 0.4f, 1.6f, -10.0f, 10.0f},                          // the floor
    Box{kBridgeX0 + 2.0f, kBridgeX1 - 2.0f, 3.4f, 4.4f, kBridgeZ0 + 0.3f, kBridgeZ0 + 1.2f}, // the deck's rail
    Box{kStripX0, kStripX1, 0.4f, 1.2f, kTileZ0 - 1.0f, kTileZ1 + 1.0f},                     // the box tiles
    Box{kStripX0, kStripX1, 0.4f, 1.2f, kSeamZ0 - 1.0f, kSeamZ1 + 1.0f},                     // the seam strip
    Box{kDenseX0, kDenseX0 + kDenseSize, 0.4f, 0.9f, kDenseZ0, kDenseZ0 + kDenseSize},       // dense, past the cap
    Box{kWallX0, kWallX1, 0.6f, 2.0f, kSegWallFaceZ + 0.2f, kSegWallFaceZ + 1.5f},           // the 2 m segments
    Box{kRampX0 - 2.0f, kRampX0 + 7.0f, 0.4f, 3.0f, kRampZ[1] - 4.0f, kRampZ[1] + 4.0f},     // a ramp
    Box{kCornerX - 1.5f, kCornerX - 0.4f, 0.6f, 2.0f, kWallFaceZ + 0.4f, kWallFaceZ + 1.5f}, // the inside corner
};

#ifdef KR_SANITIZE
constexpr int kQuestions = 300;
constexpr int kOracleQuestions = 96;
constexpr int kEdgeLengths = 400; // x 9 start heights
#else
constexpr int kQuestions = 3000;
constexpr int kOracleQuestions = 1200;
constexpr int kEdgeLengths = 4000;
#endif

[[nodiscard]] Vec3 randomIn(Rng& rng, const Box& b)
{
    const float x = kr::core::lerp(b.x0, b.x1, rng.nextFloat01());
    const float y = kr::core::lerp(b.y0, b.y1, rng.nextFloat01());
    const float z = kr::core::lerp(b.z0, b.z1, rng.nextFloat01());
    return {x, y, z};
}

// A kart's attitude: any heading, up to about 15 degrees of pitch and roll.
[[nodiscard]] Quat randomAttitude(Rng& rng)
{
    const auto turn = [](Vec3 axis, float angle) {
        float s = 0.0f;
        float c = 1.0f;
        kr::core::det::sinCos(0.5f * angle, s, c);
        return Quat{axis.x * s, axis.y * s, axis.z * s, c};
    };
    const Quat yaw = turn({0.0f, 1.0f, 0.0f}, kr::core::kTwoPi * rng.nextFloat01());
    const Quat pitch = turn({1.0f, 0.0f, 0.0f}, 0.5f * (rng.nextFloat01() - 0.5f));
    const Quat roll = turn({0.0f, 0.0f, 1.0f}, 0.5f * (rng.nextFloat01() - 0.5f));
    return kr::core::normalized(yaw * pitch * roll);
}

// A kart's down, tilted by up to about `lean` radians from straight down.
[[nodiscard]] Vec3 randomDown(Rng& rng, float lean)
{
    return kr::core::normalized(
        Vec3{2.0f * lean * (rng.nextFloat01() - 0.5f), -1.0f, 2.0f * lean * (rng.nextFloat01() - 0.5f)});
}

// Two answers that are the same to the bit, every listed hit and every field.
[[nodiscard]] bool sameAnswer(const HitList& a, const HitList& b)
{
    if (a.count != b.count || a.overflow != b.overflow) {
        return false;
    }
    for (int i = 0; i < a.count; ++i) {
        const QueryHit& x = a.hits[static_cast<std::size_t>(i)];
        const QueryHit& y = b.hits[static_cast<std::size_t>(i)];
        const std::array<float, 8> xf{x.fraction, x.normal.x, x.normal.y, x.normal.z,
                                      x.point.x,  x.point.y,  x.point.z,  x.depth};
        const std::array<float, 8> yf{y.fraction, y.normal.x, y.normal.y, y.normal.z,
                                      y.point.x,  y.point.y,  y.point.z,  y.depth};
        if (x.body != y.body || x.subShape != y.subShape ||
            std::bit_cast<std::array<uint32_t, 8>>(xf) != std::bit_cast<std::array<uint32_t, 8>>(yf)) {
            return false;
        }
    }
    return true;
}

// Whether a unit normal is straight up, give or take `tolerance` in each component.
[[nodiscard]] bool nearlyUp(Vec3 n, float tolerance)
{
    return std::fabs(n.x) <= tolerance && std::fabs(n.y - 1.0f) <= tolerance && std::fabs(n.z) <= tolerance;
}

// The plane's answer of castWheelProbe: one hit, straight up, on no triangle in particular.
[[nodiscard]] bool planeAnswer(const HitList& h)
{
    return h.count == 1 && h.overflow == 0 && h.hits[0].subShape == 0 && h.hits[0].normal == Vec3{0.0f, 1.0f, 0.0f};
}

// ---- other threads and other arenas --------------------------------------------------------------------------------

// The proving grounds, built on this thread the first time and asked from a second thread by the cases below: a
// counted misuse, deliberately, on a world of this file's own, so that the shared world's count stays 0.
[[nodiscard]] const std::shared_ptr<const PhysicsWorld>& askedFromAnotherThread()
{
    static const std::shared_ptr<const PhysicsWorld> world =
        std::make_shared<const PhysicsWorld>(provingGrounds(), HandlingDef{});
    return world;
}

// Runs `f` on a new thread, in the simulation's floating-point state (a new thread does not reliably start in it,
// ADR-002 rule 4), and waits for it.
template <typename F> void onAnotherThread(F f)
{
    std::thread thread([&f] {
        const ScopedSimFpState fpState;
        f();
    });
    thread.join();
}

// An arena of this file's own, for what the proving grounds lack (the Task 23 review's E3 and m6):
//  - a raised flat floor with a hole that no other body fills;
//  - twenty small posts whose nearest faces are 2.54 m from kPostsProbe in x: beyond the reach of a probe there, but
//    within the 2.5 m a region reaches, so that a region gathered for that probe would hold the posts and the floor,
//    more bodies than a region holds;
//  - one mesh whose lower floor lies under a higher grid of its own.
constexpr float kFloorY = 3.0f;
constexpr Vec3 kPostsProbe{0.0f, kFloorY + 0.6f, 0.0f};
constexpr Rect kHole{8.0f, 8.0f, 10.0f, 10.0f};
constexpr float kLowerY = 2.0f, kUpperY = 3.0f;

[[nodiscard]] Grid flatGrid(Vec3 origin, int cells, uint32_t seed)
{
    Grid g;
    g.origin = origin;
    g.du = {1.0f, 0.0f, 0.0f};
    g.dv = {0.0f, 0.0f, 1.0f};
    g.nu = cells;
    g.nv = cells;
    g.normal = {0.0f, 1.0f, 0.0f};
    g.seed = seed;
    return g;
}

[[nodiscard]] ArenaDef leverArena()
{
    ArenaDef arena;
    arena.name = "lever arena";
    Grid floor = flatGrid({-20.0f, kFloorY, -20.0f}, 40, 1);
    floor.holes = {kHole};
    arena.parts.emplace_back(MeshPart{{floor}});
    for (int i = 0; i < 20; ++i) {
        const Vec3 centre{2.6f, kFloorY + 0.3f + 0.15f * static_cast<float>(i / 5),
                          -0.3f + 0.15f * static_cast<float>(i % 5)};
        arena.parts.emplace_back(BoxPart{centre, {0.06f, 0.06f, 0.06f}});
    }
    // The lower floor, 20 x 20 m, and over part of it a 4 x 4 m grid 1 m higher, both one mesh.
    arena.parts.emplace_back(
        MeshPart{{flatGrid({30.0f, kLowerY, -10.0f}, 20, 2), flatGrid({36.0f, kUpperY, -2.0f}, 4, 3)}});
    return arena;
}

} // namespace

TEST_SUITE("sim/world-levers") {
TEST_CASE("lever 1: a chassis in the air, or riding on its wheels, touches nothing; one at the floor, or a NaN, may")
{
    const auto world = provingGroundsWorld();
    const ScopedSimFpState fpState;
    const HandlingDef h;
    const Quat heading = yawRotation(0.7f);
    const Vec3 move{0.3f, -0.01f, 0.1f};
    CHECK_FALSE(world->mayTouchBodies(QueryShape::Chassis, heading, {kOpenX, 20.0f, 0.0f}, move));
    // At ride height the chassis is 15 cm clear of the floor: the case lever 1 is for.
    CHECK_FALSE(world->mayTouchBodies(QueryShape::Chassis, heading, {kOpenX, rideHeight(h), 0.0f}, move));
    CHECK(world->mayTouchBodies(QueryShape::Chassis, heading, {kOpenX, 0.44f, 0.0f}, move));
    CHECK(world->mayTouchBodies(QueryShape::Chassis, heading, {kOpenX, 20.0f, 0.0f}, {0.0f, -19.6f, 0.0f}));
    CHECK(world->mayTouchBodies(QueryShape::Chassis, heading, {std::numeric_limits<float>::quiet_NaN(), 1.0f, 0.0f},
                                move));
}

TEST_CASE("lever 1: where mayTouchBodies says no, the chassis's cast and its overlaps at both ends find nothing")
{
    const auto world = provingGroundsWorld();
    const ScopedSimFpState fpState;
    Rng rng(0x7461'736b'3233ULL, 1);
    HitList hits;
    int clear = 0;
    int touching = 0;
    int foundAnyway = 0;
    for (int i = 0; i < kQuestions; ++i) {
        const Vec3 from = randomIn(rng, kChassisBoxes[static_cast<std::size_t>(i) % kChassisBoxes.size()]);
        const Quat attitude = randomAttitude(rng);
        const Vec3 move{1.4f * (rng.nextFloat01() - 0.5f), rng.nextFloat01() - 0.7f, 1.4f * (rng.nextFloat01() - 0.5f)};
        if (world->mayTouchBodies(QueryShape::Chassis, attitude, from, move)) {
            ++touching;
            continue;
        }
        ++clear;
        world->castShape(QueryShape::Chassis, attitude, from, move, true, hits);
        foundAnyway += hits.count;
        world->collideShape(QueryShape::Chassis, attitude, from, true, hits);
        foundAnyway += hits.count;
        world->collideShape(QueryShape::Chassis, attitude, from + move, true, hits);
        foundAnyway += hits.count;
    }
    CHECK(foundAnyway == 0);
    // Not vacuous: both answers came up often.
    CHECK(clear > kQuestions / 10);
    CHECK(touching > kQuestions / 10);
}

TEST_CASE("lever 2: a query's answer does not depend on what the world was asked before")
{
    // The world keeps the bodies near its recent queries in regions, which the order of the queries fills differently.
    // The same chassis casts and overlaps asked forwards, backwards, and each after a question elsewhere in the arena
    // (which gathers a new region every time) must get the same answers, to the bit.
    const auto world = provingGroundsWorld();
    const ScopedSimFpState fpState;
    Rng rng(0x7461'736b'3233ULL, 2);
    struct Question {
        Quat attitude;
        Vec3 from, move;
    };
    std::vector<Question> questions;
    for (int i = 0; i < kQuestions / 3; ++i) {
        const Vec3 from = randomIn(rng, kChassisBoxes[static_cast<std::size_t>(i) % kChassisBoxes.size()]);
        const Quat attitude = randomAttitude(rng);
        questions.push_back({attitude, from, {rng.nextFloat01() - 0.5f, -0.3f * rng.nextFloat01(), 0.2f}});
    }
    const auto ask = [&world](const Question& q, HitList& cast, HitList& overlap) {
        world->castShape(QueryShape::Chassis, q.attitude, q.from, q.move, true, cast);
        world->collideShape(QueryShape::Chassis, q.attitude, q.from, true, overlap);
    };
    std::vector<HitList> casts(questions.size());
    std::vector<HitList> overlaps(questions.size());
    for (std::size_t i = 0; i < questions.size(); ++i) {
        ask(questions[i], casts[i], overlaps[i]);
    }
    int differ = 0;
    int withHits = 0;
    HitList cast;
    HitList overlap;
    HitList elsewhere;
    for (std::size_t i = questions.size(); i-- > 0;) {
        ask(questions[i], cast, overlap);
        differ += !sameAnswer(cast, casts[i]) || !sameAnswer(overlap, overlaps[i]) ? 1 : 0;
        withHits += casts[i].count > 0 || overlaps[i].count > 0 ? 1 : 0;
    }
    for (std::size_t i = 0; i < questions.size(); ++i) {
        const Question& far = questions[(i + questions.size() / 2) % questions.size()];
        world->collideShape(QueryShape::Chassis, far.attitude, far.from + Vec3{37.0f, 0.0f, 0.0f}, true, elsewhere);
        ask(questions[i], cast, overlap);
        differ += !sameAnswer(cast, casts[i]) || !sameAnswer(overlap, overlaps[i]) ? 1 : 0;
    }
    CHECK(differ == 0);
    CHECK(withHits > static_cast<int>(questions.size()) / 4); // the answers compared are not all empty
}

TEST_CASE("lever 2: a wheel cast through the regions is castSphere's answer, which asks the broadphase every time")
{
    // castShape(Wheel) is served by the regions, castSphere never is, and both cast the same sphere: their answers
    // must be the same to the bit, every hit of them, over every kind of ground and the deck's rails.
    const auto world = provingGroundsWorld();
    const ScopedSimFpState fpState;
    const HandlingDef h;
    Rng rng(0x7461'736b'3233ULL, 4);
    HitList regional;
    HitList direct;
    int differ = 0;
    int withHits = 0;
    for (int i = 0; i < kQuestions; ++i) {
        const Vec3 from = randomIn(rng, kWheelBoxes[static_cast<std::size_t>(i) % kWheelBoxes.size()]);
        const Vec3 move{rng.nextFloat01() - 0.5f, -1.2f * rng.nextFloat01(), rng.nextFloat01() - 0.5f};
        world->castShape(QueryShape::Wheel, Quat{}, from, move, false, regional);
        world->castSphere(h.wheelRadius, from, move, direct);
        differ += sameAnswer(regional, direct) ? 0 : 1;
        withHits += direct.count > 0 ? 1 : 0;
    }
    CHECK(differ == 0);
    CHECK(withHits > kQuestions / 4);
}

TEST_CASE("lever 2: at the very edge of a cast's reach, a region takes a body exactly when Jolt's broadphase does")
{
    // The Task 23 re-review's B1. Spheres cast straight down onto the box tiles, each move ending within 4 ulps of
    // touching a tile's top. There the broadphase's entry fraction and the narrow phase's touch round apart on either
    // side of the early-out, so the narrow phase can touch a body that Jolt's broadphase never hands it: a region must
    // leave that body out too, and castInRegion does so only by computing Jolt's own test. That is the risk this guards
    // on a Jolt upgrade: castInRegion's single-box RayAABox must keep rounding exactly as the quadtree's four-wide
    // RayAABox4 does, and these casts are where a difference shows. castShape(Wheel) is served by the regions and
    // castSphere never is, so the two must agree to the bit.
    const auto world = provingGroundsWorld();
    const ScopedSimFpState fpState;
    const HandlingDef h;
    const float r = h.wheelRadius;
    HitList regional;
    HitList jolt;
    int asked = 0;
    int differ = 0;
    int joltHits = 0;
    for (int k = 0; k < kEdgeLengths; ++k) {
        const float length = 0.35f + 0.00031f * static_cast<float>(k);   // moves from 0.35 m to about 1.59 m
        const float x = 10.37f + 0.0173f * static_cast<float>(k % 3000); // over the 1 m tiles, x in [10, 62]
        const float z = 57.3f + 0.0011f * static_cast<float>(k % 997);
        // Start heights from 4 ulps below to 4 above the one from which the sphere's bottom ends exactly at y = 0.
        float y = r + length;
        for (int s = 0; s < 4; ++s) {
            y = std::nextafter(y, -1.0f);
        }
        for (int step = 0; step < 9; ++step, y = std::nextafter(y, 10.0f)) {
            const Vec3 from{x, y, z};
            const Vec3 move{0.0f, -length, 0.0f};
            world->castShape(QueryShape::Wheel, Quat{}, from, move, false, regional);
            world->castSphere(r, from, move, jolt);
            ++asked;
            differ += sameAnswer(regional, jolt) ? 0 : 1;
            joltHits += jolt.count > 0 ? 1 : 0;
        }
    }
    CHECK(differ == 0);
    // Not vacuous: the casts sit on the edge, so about half of Jolt's answers touch a tile (17,835 of 36,000 in dev).
    CHECK(joltHits > asked / 4);
    CHECK(joltHits < 3 * asked / 4);
}

TEST_CASE("lever 2: chassis casts and overlaps served by the regions are Jolt's own queries, to the bit")
{
    // The regions serve the owner's thread only: from any other thread, castShape and collideShape go to Jolt's
    // NarrowPhaseQuery itself. So a second thread is an oracle for lever 2's replication of that query, the overlap's
    // edge-removing wrapper and its flush per body included. The same chassis casts, and the overlaps at both ends of
    // each, over every kind of ground and wall, are asked on both threads and compared to the bit, the dense patch's
    // answers past the 48-hit cap among them.
    const std::shared_ptr<const PhysicsWorld>& world = askedFromAnotherThread();
    Rng rng(0x7461'736b'3233ULL, 5);
    struct Question {
        Quat attitude;
        Vec3 from, move;
    };
    struct Answers {
        HitList cast, atStart, atEnd;
    };
    std::vector<Question> questions;
    for (int i = 0; i < kOracleQuestions; ++i) {
        const Vec3 from = randomIn(rng, kJoltOracleBoxes[static_cast<std::size_t>(i) % kJoltOracleBoxes.size()]);
        const Quat attitude = randomAttitude(rng);
        questions.push_back(
            {attitude,
             from,
             {1.4f * (rng.nextFloat01() - 0.5f), 0.8f * rng.nextFloat01() - 0.6f, 1.4f * (rng.nextFloat01() - 0.5f)}});
    }
    const auto ask = [&world](const Question& q, Answers& a) {
        world->castShape(QueryShape::Chassis, q.attitude, q.from, q.move, true, a.cast);
        world->collideShape(QueryShape::Chassis, q.attitude, q.from, true, a.atStart);
        world->collideShape(QueryShape::Chassis, q.attitude, q.from + q.move, true, a.atEnd);
    };
    std::vector<Answers> regional(questions.size());
    {
        const ScopedSimFpState fpState;
        for (std::size_t i = 0; i < questions.size(); ++i) {
            ask(questions[i], regional[i]);
        }
    }
    const uint64_t violationsBefore = world->ownerThreadViolations();
    std::vector<Answers> jolts(questions.size());
    onAnotherThread([&] {
        for (std::size_t i = 0; i < questions.size(); ++i) {
            ask(questions[i], jolts[i]);
        }
    });
    int differ = 0;
    int overCap = 0;
    int withHits = 0;
    for (std::size_t i = 0; i < questions.size(); ++i) {
        const Answers& a = regional[i];
        const Answers& b = jolts[i];
        differ +=
            sameAnswer(a.cast, b.cast) && sameAnswer(a.atStart, b.atStart) && sameAnswer(a.atEnd, b.atEnd) ? 0 : 1;
        overCap += (a.cast.overflow > 0 ? 1 : 0) + (a.atStart.overflow > 0 ? 1 : 0) + (a.atEnd.overflow > 0 ? 1 : 0);
        withHits += a.cast.count > 0 || a.atStart.count > 0 || a.atEnd.count > 0 ? 1 : 0;
    }
    CHECK(differ == 0);
    // Not vacuous: the answers have hits, some past the cap, and every one of the second thread's queries was counted
    // as another thread's, so none of them was served by a region.
    CHECK(withHits > kOracleQuestions / 4);
    CHECK(overCap > 0);
    CHECK(world->ownerThreadViolations() - violationsBefore == 3 * questions.size());
}

TEST_CASE("lever 3: castWheelProbe is castShape's answer, exact off flat ground and its first hit to a few bits on it")
{
    const auto world = provingGroundsWorld();
    const ScopedSimFpState fpState;
    const HandlingDef h;
    const float castLength = h.restLength + h.probeExtra;
    Rng rng(0x7461'736b'3233ULL, 3);
    // Jolt's cast converges on the contact to within its tolerance, and at a triangle's edge or corner its normal can
    // lean by a hair: the plane's answer is held to that, not to the bit.
    constexpr float kFractionTolerance = 1.0e-5f; // about 10 micrometres of the 0.95 m cast
    constexpr float kNormalTolerance = 1.0e-5f;
    HitList full;
    HitList probe;
    int exact = 0;
    int onPlane = 0;
    int otherwise = 0;
    float worstFraction = 0.0f;
    for (int i = 0; i < kQuestions; ++i) {
        const Vec3 hardpoint = randomIn(rng, kWheelBoxes[static_cast<std::size_t>(i) % kWheelBoxes.size()]);
        const Vec3 down = randomDown(rng, 0.25f); // up to about 15 degrees
        world->castShape(QueryShape::Wheel, Quat{}, hardpoint, down * castLength, false, full);
        world->castWheelProbe(hardpoint, down * castLength, probe);
        if (sameAnswer(probe, full)) {
            ++exact;
            continue;
        }
        // The plane's answer: its one hit is Jolt's first, on the same body, straight up as Jolt's is.
        if (planeAnswer(probe) && full.count >= 1 && probe.hits[0].body == full.hits[0].body &&
            full.hits[0].fraction > 0.0f && nearlyUp(full.hits[0].normal, kNormalTolerance)) {
            ++onPlane;
            worstFraction = std::max(worstFraction, std::fabs(probe.hits[0].fraction - full.hits[0].fraction));
        } else {
            ++otherwise;
        }
    }
    CHECK(otherwise == 0);
    CHECK(worstFraction <= kFractionTolerance);
    // Not vacuous: the flat floor and deck answer by the plane, the rest exactly.
    CHECK(onPlane > kQuestions / 20);
    CHECK(exact > kQuestions / 4);
}

TEST_CASE("lever 3: next to a rail, on bumps, on a ramp, starting at or in the floor, or going up, it is castShape")
{
    const auto world = provingGroundsWorld();
    const ScopedSimFpState fpState;
    const HandlingDef h;
    const float r = h.wheelRadius;
    const Vec3 down{0.0f, -(h.restLength + h.probeExtra), 0.0f};
    const float deckZ = 0.5f * (kBridgeZ0 + kBridgeZ1);
    struct Probe {
        const char* where;
        Vec3 from, displacement;
    };
    const std::array probes = {
        Probe{"next to the deck's rail", {60.0f, 3.0f + r + 0.2f, kBridgeZ0 + 0.35f}, down},
        Probe{"on the dense patch", {kDenseX0 + 1.3f, r + 0.2f, kDenseZ0 + 2.1f}, down},
        Probe{"on the 25 degree ramp", {kRampX0 + 3.0f, 2.0f, kRampZ[1]}, down},
        Probe{"over the seam strip", {40.0f, r + 0.2f, 20.0f}, down},
        Probe{"half a millimetre over the floor", {kOpenX, r + 0.0005f, 3.0f}, down},
        Probe{"sunk into the floor", {kOpenX, r - 0.05f, 3.0f}, down},
        Probe{"going up", {kOpenX, r + 0.2f, 3.0f}, Vec3{0.0f, 0.95f, 0.0f}},
        Probe{"from under the deck", {60.0f, r + 0.2f, deckZ}, Vec3{0.0f, 0.95f, 0.0f}},
    };
    HitList full;
    HitList probe;
    for (const Probe& p : probes) {
        INFO(p.where);
        world->castShape(QueryShape::Wheel, Quat{}, p.from, p.displacement, false, full);
        world->castWheelProbe(p.from, p.displacement, probe);
        CHECK(sameAnswer(probe, full));
    }
}

TEST_CASE("lever 3: castWheelProbe gives the owner's answer on any other thread, to the bit")
{
    // On the deck top the plane answers, and its fraction differs from Jolt's cast in the last bits there. A second
    // thread asking the same questions must get the plane's answers too, not Jolt's: which way a probe is answered is
    // decided by the question and the arena alone.
    const std::shared_ptr<const PhysicsWorld>& world = askedFromAnotherThread();
    const HandlingDef h;
    const float castLength = h.restLength + h.probeExtra;
    Rng rng(0x7461'736b'3233ULL, 6);
    constexpr int kProbes = 200;
    // Within reach of the deck top and clear of its rails, tilted up to about 9 degrees.
    std::vector<Vec3> hardpoints;
    std::vector<Vec3> moves;
    for (int i = 0; i < kProbes; ++i) {
        hardpoints.push_back(randomIn(rng, Box{kBridgeX0 + 2.0f, kBridgeX1 - 2.0f, kBridgeTop + 0.32f,
                                               kBridgeTop + 0.9f, kBridgeZ0 + 0.9f, kBridgeZ1 - 0.9f}));
        moves.push_back(randomDown(rng, 0.15f) * castLength);
    }
    // And five spots right by a rail (the Task 23 re-review's P1), straight down. The box castWheelProbe tests for
    // other bodies is the sphere's sweep grown by 1 cm (PhysicsWorld.cpp's kRegionPad), so here it ends 5 mm short of
    // the rail's box, while the broadphase query of the direct path, padded by another centimetre, does reach the rail.
    // Both ways (the owner's region, the other thread's broadphase query) must leave the rail out by the one test on
    // the unpadded box, and answer by the plane.
    constexpr int kRailSpots = 5;
    const float railSpotZ = kBridgeZ0 + kRailThick + h.wheelRadius + 0.015f;
    for (int i = 0; i < kRailSpots; ++i) {
        hardpoints.push_back({30.0f + 9.7f * static_cast<float>(i), kBridgeTop + h.wheelRadius + 0.2f, railSpotZ});
        moves.push_back(Vec3{0.0f, -castLength, 0.0f});
    }
    std::vector<HitList> owners(hardpoints.size());
    std::vector<HitList> others(hardpoints.size());
    {
        const ScopedSimFpState fpState;
        for (std::size_t i = 0; i < owners.size(); ++i) {
            world->castWheelProbe(hardpoints[i], moves[i], owners[i]);
        }
    }
    onAnotherThread([&] {
        for (std::size_t i = 0; i < others.size(); ++i) {
            world->castWheelProbe(hardpoints[i], moves[i], others[i]);
        }
    });
    const auto firstRailSpot = static_cast<std::size_t>(kProbes);
    int differ = 0;
    int byThePlane = 0;
    int railSpotsByThePlane = 0;
    for (std::size_t i = 0; i < owners.size(); ++i) {
        differ += sameAnswer(owners[i], others[i]) ? 0 : 1;
        byThePlane += i < firstRailSpot && planeAnswer(owners[i]) ? 1 : 0;
        railSpotsByThePlane += i >= firstRailSpot && planeAnswer(owners[i]) && planeAnswer(others[i]) ? 1 : 0;
    }
    CHECK(differ == 0);
    CHECK(byThePlane > kProbes / 2); // the plane's answers are what was compared
    CHECK(railSpotsByThePlane == kRailSpots);
}

TEST_CASE("lever 3: where too many bodies are near for a region, a probe's answer still does not depend on the past")
{
    // The Task 23 review's E3. A region gathered for a probe at kPostsProbe meets the floor and twenty posts, more
    // bodies than a region holds, so on a fresh world that probe goes without one. A probe 1 m further from the posts
    // gathers a region without them, which then serves the first. So the same probes, asked of a fresh world and of one
    // that was asked that other probe first, take the two ways to their answers, and must get the same bits: the
    // plane's.
    const auto fresh = std::make_shared<const PhysicsWorld>(leverArena(), HandlingDef{});
    const auto primed = std::make_shared<const PhysicsWorld>(leverArena(), HandlingDef{});
    const ScopedSimFpState fpState;
    const HandlingDef h;
    const float castLength = h.restLength + h.probeExtra;
    Rng rng(0x7461'736b'3233ULL, 7);
    constexpr int kProbes = 40;
    HitList alone;
    HitList earlier;
    HitList after;
    int differ = 0;
    int byThePlane = 0;
    for (int i = 0; i < kProbes; ++i) {
        const Vec3 hardpoint = kPostsProbe + Vec3{0.2f * (rng.nextFloat01() - 0.5f), 0.2f * rng.nextFloat01(),
                                                  0.2f * (rng.nextFloat01() - 0.5f)};
        const Vec3 move = randomDown(rng, 0.1f) * castLength;
        fresh->castWheelProbe(hardpoint, move, alone);
        primed->castWheelProbe(hardpoint - Vec3{1.0f, 0.0f, 0.0f}, move, earlier);
        primed->castWheelProbe(hardpoint, move, after);
        differ += sameAnswer(alone, after) ? 0 : 1;
        byThePlane += planeAnswer(alone) ? 1 : 0;
    }
    CHECK(differ == 0);
    CHECK(byThePlane == kProbes);
    // The case is the one it means to be: every probe on the fresh world went without a region, none on the other.
    CHECK(fresh->regionOverflows() == static_cast<uint64_t>(kProbes));
    CHECK(primed->regionOverflows() == 0);
}

TEST_CASE("lever 3: by a hole no body fills, and on a floor under a higher grid of its own mesh, it is castShape")
{
    // The flat-area rules the proving grounds never test: a hole whose every neighbouring footprint must keep off the
    // plane, and a grid that is not its mesh's top. Each spot's probe must be castShape's answer, to the bit.
    const auto world = std::make_shared<const PhysicsWorld>(leverArena(), HandlingDef{});
    const ScopedSimFpState fpState;
    const HandlingDef h;
    const float r = h.wheelRadius;
    const Vec3 down{0.0f, -(h.restLength + h.probeExtra), 0.0f};
    const float holeX = 0.5f * (kHole.x0 + kHole.x1);
    const float holeZ = 0.5f * (kHole.z0 + kHole.z1);
    const float overFloor = kFloorY + r + 0.2f;
    const float overLower = kLowerY + r + 0.2f;
    struct Spot {
        const char* where;
        Vec3 from;
    };
    const std::array spots = {
        Spot{"over the hole", {holeX, overFloor, holeZ}},
        Spot{"beside the hole, -x", {kHole.x0 - 0.5f, overFloor, holeZ}},
        Spot{"beside the hole, +x", {kHole.x1 + 0.5f, overFloor, holeZ}},
        Spot{"beside the hole, -z", {holeX, overFloor, kHole.z0 - 0.5f}},
        Spot{"beside the hole, +z", {holeX, overFloor, kHole.z1 + 0.5f}},
        Spot{"on the lower floor, under the higher grid of its mesh", {38.0f, overLower, 0.0f}},
        Spot{"on the lower floor, beside the higher grid of its mesh", {32.0f, overLower, -8.0f}},
    };
    HitList full;
    HitList probe;
    for (const Spot& s : spots) {
        INFO(s.where);
        world->castShape(QueryShape::Wheel, Quat{}, s.from, down, false, full);
        world->castWheelProbe(s.from, down, probe);
        CHECK(sameAnswer(probe, full));
    }
    // Not vacuous: the plane does answer on this arena's floor away from the hole, and on top of the higher grid.
    world->castWheelProbe({-5.0f, overFloor, -5.0f}, down, probe);
    CHECK(planeAnswer(probe));
    world->castWheelProbe({38.0f, kUpperY + r + 0.2f, 0.0f}, down, probe);
    CHECK(planeAnswer(probe));
}
} // TEST_SUITE("sim/world-levers")
