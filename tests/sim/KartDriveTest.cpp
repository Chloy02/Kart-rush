// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The kart drive phase (Task 10, ADR-003 phases 1 and 2; S1's phaseDrive): the handling numbers S1 measured, the probe
// rules that keep a wheel off geometry it starts inside, the air and landing rules, and what the phase writes. Each
// case drives a kart on the proving grounds' open floor, applying phase 1-2's displacement itself; flat ground has no
// contacts, so no chassis sweep is needed.
#include "core/DetMath.hpp"
#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/Phases.hpp"
#include "sim/SimTypes.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"
#include "support/MathTestSupport.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>

using namespace kr::sim;
using kr::core::dot;
using kr::core::length;
using kr::core::Quat;
using kr::core::rotate;
using kr::core::ScopedSimFpState;
using kr::core::Vec3;
using kr::test::hasNaN;
using namespace kr::sim::proving;

namespace {

// The one world every case drives in: the proving grounds, built on first use.
const PhysicsWorld& sharedWorld()
{
    static const PhysicsWorld world(provingGrounds(), HandlingDef{});
    return world;
}

// S1's Harness::setInput: a fraction of full lock, truncated toward zero, as the input byte.
InputCmd input(float throttle, float steer)
{
    return {static_cast<int8_t>(steer * 127.0f), static_cast<int8_t>(throttle * 127.0f), 0, 0};
}

// One kart driven by phase 1-2 alone. A case that needs another handling table copies it into `h` before a tick.
struct Drive {
    const PhysicsWorld& world = sharedWorld();
    HandlingDef h;
    KartState kart{};
    KartScratch scratch{};
    StepDiagnostics diag{};

    Drive(Vec3 position, float yawRad, float speed) { placeKart(kart, h, position, yawRad, speed); }

    void tick(InputCmd cmd)
    {
        driveKart(world, h, kart, cmd, scratch, diag);
        kart.position += scratch.displacement;
    }

    [[nodiscard]] float speed() const { return length(kart.velocity); }
    [[nodiscard]] float planarSpeed() const { return length({kart.velocity.x, 0.0f, kart.velocity.z}); }
};

// A rotation of `angleRad` about local +Z (a roll): tilts the kart's up vector towards -X.
Quat rollRotation(float angleRad)
{
    float s = 0.0f;
    float c = 0.0f;
    kr::core::det::sinCos(0.5f * angleRad, s, c);
    return {0.0f, 0.0f, s, c};
}

// The kart's up vector in the world.
Vec3 upOf(const KartState& k)
{
    return rotate(k.orientation, {0.0f, 1.0f, 0.0f});
}

} // namespace

TEST_SUITE("sim/kart-drive") {
TEST_CASE("0 to 95% of top speed in 1.73 s")
{
    const ScopedSimFpState fpState;
    Drive d({kOpenX, rideHeight(HandlingDef{}), 0.0f}, 0.0f, 0.0f);
    float t95 = -1.0f;
    for (int t = 0; t < 360 && t95 < 0.0f; ++t) {
        d.tick(input(1.0f, 0.0f));
        if (d.speed() >= 0.95f * d.h.topSpeed) {
            t95 = static_cast<float>(t + 1) / 60.0f;
        }
    }
    CHECK(t95 >= 1.70f);
    CHECK(t95 <= 1.77f);
}

TEST_CASE("braking from 20 m/s stops in 6.2 m")
{
    const ScopedSimFpState fpState;
    Drive d({kOpenX, rideHeight(HandlingDef{}), -60.0f}, 0.0f, 20.0f);
    const float z0 = d.kart.position.z;
    float distance = -1.0f;
    for (int t = 0; t < 300; ++t) {
        d.tick(input(-1.0f, 0.0f));
        if (d.kart.velocity.z < 0.25f) {
            distance = d.kart.position.z - z0;
            break;
        }
    }
    CHECK(distance >= 6.0f);
    CHECK(distance <= 6.4f);
}

TEST_CASE("reverse caps at 12 m/s")
{
    const ScopedSimFpState fpState;
    Drive d({kOpenX, rideHeight(HandlingDef{}), 60.0f}, 0.0f, 0.0f);
    float peak = 0.0f;
    for (int t = 0; t < 300; ++t) {
        d.tick(input(-1.0f, 0.0f));
        peak = std::max(peak, d.speed());
    }
    CHECK(peak >= 11.9f);
    CHECK(peak <= 12.1f);
}

TEST_CASE("turn radius and slip at full steer")
{
    const ScopedSimFpState fpState;
    struct Expected {
        float speed, radius, radiusTolerance, slip, slipTolerance;
    };
    // S1's method: hold the speed with on/off throttle at full lock, and average the radius (planar speed over yaw
    // rate) and the slip over ticks 120-239.
    for (const Expected& e : {Expected{10.0f, 6.2f, 0.2f, 0.03f, 0.02f}, Expected{20.0f, 9.6f, 0.3f, 0.62f, 0.05f}}) {
        INFO("speed " << e.speed);
        Drive d({kOpenX, rideHeight(HandlingDef{}), 0.0f}, 0.0f, e.speed);
        double sumRadius = 0.0;
        double sumSlip = 0.0;
        int samples = 0;
        for (int t = 0; t < 240; ++t) {
            d.tick(input(d.speed() < e.speed ? 1.0f : 0.0f, 1.0f));
            if (t < 120) {
                continue;
            }
            const float yawRate = std::fabs(d.kart.angularVelocity.y);
            const Vec3 forward = rotate(d.kart.orientation, {0.0f, 0.0f, 1.0f});
            const Vec3 right = rotate(d.kart.orientation, {1.0f, 0.0f, 0.0f});
            const float vf = std::fabs(dot(d.kart.velocity, forward));
            const float vs = std::fabs(dot(d.kart.velocity, right));
            if (yawRate > 1e-3f) {
                sumRadius += static_cast<double>(d.planarSpeed() / yawRate);
                sumSlip += static_cast<double>(vs / (vs + vf + 1e-3f));
                ++samples;
            }
        }
        REQUIRE(samples > 0);
        const float radius = static_cast<float>(sumRadius / samples);
        const float slip = static_cast<float>(sumSlip / samples);
        CHECK(radius >= e.radius - e.radiusTolerance);
        CHECK(radius <= e.radius + e.radiusTolerance);
        CHECK(slip >= e.slip - e.slipTolerance);
        CHECK(slip <= e.slip + e.slipTolerance);
    }
}

TEST_CASE("probe hits that start inside geometry are ignored")
{
    const ScopedSimFpState fpState;
    // The bridge's -z railing: x 20..100, y 3..4, z -43..-42.8, on a deck whose top is at y 3. Both front wheels (1 is
    // the front-left: local +x, +z for a kart facing +z) have their hardpoints at z = -42.9, the railing's middle.
    const float railMidZ = kBridgeZ0 + 0.5f * kRailThick;
    const HandlingDef h;
    const float castLength = h.restLength + h.probeExtra;
    // 4.1 to 4.2: on the rail's top face, the wheel sphere overlapping it by 0.2 to 0.1 m, with the deck 0.8 m below.
    // The last is the deck's ride height: the hardpoint inside the rail, the deck within the spring's reach.
    for (const float height : {4.1f, 4.15f, 4.2f, kBridgeTop + rideHeight(h)}) {
        INFO("hardpoint y " << height);
        const Vec3 position{60.0f, height, railMidZ - h.hardpointZ};
        Drive d(position, 0.0f, 0.0f);

        // The geometry is as claimed: the probe's first hit is the rail's, at fraction 0. On top of the rail its normal
        // is up, which is the hit that rolled S1's kart through 102 degrees until the probe rule skipped it.
        HitList hits;
        sharedWorld().castShape(QueryShape::Wheel, Quat{}, position + Vec3{h.hardpointX, h.hardpointY, h.hardpointZ},
                                {0.0f, -castLength, 0.0f}, false, hits);
        REQUIRE(hits.count >= 1);
        REQUIRE(hits.hits[0].fraction == 0.0f);
        if (height > kBridgeTop + kRailHeight) {
            REQUIRE(hits.hits[0].normal.y > 0.2f);
        }

        d.tick(input(0.0f, 0.0f));

        // That wheel reports either no contact or one on the deck below, never on the rail: a rail contact would be at
        // distance 0, the full compression.
        const float deckDistance = height - h.wheelRadius - kBridgeTop;
        if (deckDistance <= h.restLength) {
            CHECK((d.kart.flags & kWheel1) != 0);
            CHECK(d.kart.suspension[1] == doctest::Approx(h.restLength - deckDistance).epsilon(0.01));
        } else {
            CHECK((d.kart.flags & kWheel1) == 0);
            CHECK(d.kart.suspension[1] == 0.0f);
        }
        CHECK(d.kart.suspension[1] < h.maxCompression);
        // Nothing launched it, and nothing rolled it.
        CHECK(d.kart.velocity.y < 0.5f);
        CHECK(length(d.kart.angularVelocity) < 0.5f);
        CHECK_FALSE(hasNaN(d.kart.velocity));
    }
}

TEST_CASE("probe hits on walls and edges are not ground")
{
    const ScopedSimFpState fpState;
    // The 1 m ledge's -x face is at x = 20. A wheel 0.299 m outside it, 1.3 m up and cast down, meets only the ledge's
    // top edge, sideways: a normal whose y is far under 0.2. The floor, 0.95 m below its start, is out of reach.
    const HandlingDef h;
    const float centreX = kLedgeX0 - 0.299f;
    const Vec3 position{centreX - h.hardpointX, 1.3f, -100.0f - h.hardpointZ};
    Drive d(position, 0.0f, 0.0f);

    HitList hits;
    sharedWorld().castShape(QueryShape::Wheel, Quat{}, position + Vec3{h.hardpointX, h.hardpointY, h.hardpointZ},
                            {0.0f, -(h.restLength + h.probeExtra), 0.0f}, false, hits);
    REQUIRE(hits.count >= 1);
    REQUIRE(hits.hits[0].fraction > 0.0f);
    REQUIRE(hits.hits[0].normal.y < 0.2f);
    REQUIRE(hits.hits[0].normal.y > 0.0f);

    d.tick(input(0.0f, 0.0f));
    CHECK((d.kart.flags & 0xF) == 0);
    CHECK(d.scratch.wheelContacts == 0);
    CHECK(d.kart.suspension == std::array<float, kNumWheels>{});
}

TEST_CASE("grounded needs two wheels on the ground")
{
    const ScopedSimFpState fpState;
    // The 1 m ledge spans x 20..60 and z -120..-80. A kart with its centre on the -x edge has its two +x wheels over
    // the ledge and its two -x wheels 0.4 m beyond it, over nothing within reach. At the ledge's -z end it has just
    // one wheel over it, the one at (+x, -z): the front wheels are 0.7 m past the end.
    const float ride = kLedgeTop + rideHeight(HandlingDef{});
    Drive two({kLedgeX0, ride, -100.0f}, 0.0f, 0.0f);
    two.tick(input(1.0f, 0.0f));
    CHECK(two.scratch.wheelContacts == 2);
    CHECK((two.kart.flags & (0xF | kGrounded)) == (kWheel1 | kWheel3 | kGrounded));
    CHECK(two.kart.velocity.z > 0.3f); // the throttle drives it

    Drive one({kLedgeX0, ride, kLedgeZ1}, 0.0f, 0.0f);
    one.tick(input(1.0f, 0.0f));
    CHECK(one.scratch.wheelContacts == 1);
    CHECK((one.kart.flags & (0xF | kGrounded)) == kWheel3);
    CHECK(one.kart.velocity.z == 0.0f); // nothing drives it, and nothing pulls it ahead
    CHECK(one.kart.velocity.y < -0.1f); // it falls, held up by one spring only
}

TEST_CASE("suspension: the spring pushes with a damper that differs by stroke, and compression saturates")
{
    const ScopedSimFpState fpState;
    HandlingDef h;
    h.reboundRatio = 0.3f; // against the bump's 0.7, so that the two strokes can be told apart
    const float ride = rideHeight(h);
    const float rest = restCompression(h);
    const float omega = 2.0f * kr::core::kPi * h.springHz;
    const float rate = 0.25f * omega * omega;
    auto verticalVelocity = [&](float previousCompression) {
        Drive d({kOpenX, ride, 0.0f}, 0.0f, 0.0f);
        d.h = h;
        d.kart.suspension.fill(previousCompression);
        d.tick(input(0.0f, 0.0f));
        REQUIRE(d.scratch.wheelContacts == 4);
        return d.kart.velocity.y;
    };
    // Compressing from nothing: the bump coefficient 2 zeta omega / 4, 0.7. Four springs, minus gravity.
    const float bump = 0.5f * 0.7f * omega;
    CHECK(std::fabs(verticalVelocity(0.0f) - (4.0f * (rate * rest + bump * rest / kDt) - h.gravity) * kDt) < 2e-3f);
    // Extending from slightly deeper: the rebound coefficient, 0.3.
    const float rebound = 0.5f * 0.3f * omega;
    const float deeper = rest + 0.0117f;
    CHECK(std::fabs(verticalVelocity(deeper) -
                    (4.0f * (rate * rest + rebound * (rest - deeper) / kDt) - h.gravity) * kDt) < 2e-3f);

    // A rebound fast enough for the damper to out-pull the spring gives no force at all: springs push, never pull.
    CHECK(std::fabs(verticalVelocity(0.30f) + h.gravity * kDt) < 2e-3f);

    // 0.32 m up, the wheels' probes meet the floor 0.02 m from the hardpoints: past full compression, which saturates.
    Drive low({kOpenX, 0.32f, 0.0f}, 0.0f, 0.0f);
    low.tick(input(0.0f, 0.0f));
    CHECK(low.kart.suspension == std::array<float, kNumWheels>{0.30f, 0.30f, 0.30f, 0.30f});
}

TEST_CASE("an upside-down kart under the floor is not held up by the floor's underside")
{
    const ScopedSimFpState fpState;
    // The probes cast along the kart's down, here up into the open floor's underside from 0.6 m below. Back faces are
    // off, so the floor is not seen from beneath, and the kart simply falls.
    Drive d({kOpenX, -0.6f, 0.0f}, 0.0f, 0.0f);
    d.kart.orientation = rollRotation(kr::core::kPi);
    d.tick(input(0.0f, 0.0f));
    CHECK((d.kart.flags & 0xF) == 0);
    CHECK(d.scratch.wheelContacts == 0);
}

TEST_CASE("out of spring range, only gravity and pull-to-ground act")
{
    const ScopedSimFpState fpState;
    // 0.2 m above ride height the wheel spheres are 0.5 m off the floor: beyond restLength (0.35 m), within the
    // probe's 0.95 m, so the kart is near the ground and not on it.
    Drive d({kOpenX, rideHeight(HandlingDef{}) + 0.2f, 0.0f}, 0.0f, 0.0f);
    d.tick(input(0.0f, 0.0f));
    CHECK(std::fabs(d.kart.velocity.y + (17.1675f + 14.0f) * kDt) < 1e-4f);
    CHECK((d.kart.flags & (0xF | kGrounded)) == 0);
    CHECK(d.scratch.wheelContacts == 0);
    CHECK(d.kart.suspension == std::array<float, kNumWheels>{});
    CHECK(d.kart.velocity.x == 0.0f);
    CHECK(d.kart.velocity.z == 0.0f);
}

TEST_CASE("above the probe's reach, only gravity acts")
{
    const ScopedSimFpState fpState;
    Drive d({kOpenX, 5.0f, 0.0f}, 0.0f, 0.0f);
    d.tick(input(0.0f, 0.0f));
    CHECK(std::fabs(d.kart.velocity.y + 17.1675f * kDt) < 1e-4f);
}

TEST_CASE("the phase reads and writes one kart: only the drive's outputs change, never the position")
{
    const ScopedSimFpState fpState;
    Drive d({kOpenX, rideHeight(HandlingDef{}), 0.0f}, 0.4f, 12.0f);
    d.kart.health = 77;
    d.kart.boostTicks = 9;
    d.kart.weapon = 3;
    d.kart.airTicks = 2;
    const KartState before = d.kart;

    driveKart(d.world, d.h, d.kart, input(1.0f, -0.5f), d.scratch, d.diag);

    // Every byte outside the drive's outputs (velocity, angular velocity, orientation, suspension, flags and the
    // landing timer) is as it was, the position above all.
    KartState expected = d.kart;
    expected.velocity = before.velocity;
    expected.angularVelocity = before.angularVelocity;
    expected.orientation = before.orientation;
    expected.suspension = before.suspension;
    expected.flags = before.flags;
    expected.landingTicks = before.landingTicks;
    CHECK(std::memcmp(&expected, &before, sizeof before) == 0);

    CHECK(d.scratch.startPosition == before.position);
    CHECK(d.scratch.displacement == d.kart.velocity * kDt);
    CHECK(d.scratch.wheelContacts == 4);
    CHECK_FALSE(d.scratch.wasAirborne);
    CHECK(d.kart.flags == (kWheel0 | kWheel1 | kWheel2 | kWheel3 | kGrounded));
    CHECK(d.diag.hitOverflow == 0);
    // Throttle on, steering negative: speeds up along the heading, with a negative yaw rate.
    CHECK(d.speed() > 12.0f);
    CHECK(d.kart.angularVelocity.y < 0.0f);
}

TEST_CASE("a stunned or frozen kart ignores its input")
{
    const ScopedSimFpState fpState;
    const float ride = rideHeight(HandlingDef{});
    // Neutral throttle and no steering: the kart coasts, 2 m/s² of rolling resistance and a little drag.
    Drive neutral({kOpenX, ride, 0.0f}, 0.0f, 10.0f);
    neutral.tick(input(0.0f, 0.0f));
    CHECK(neutral.speed() > 9.94f);
    CHECK(neutral.speed() < 9.97f);
    for (const bool stunned : {true, false}) {
        INFO("case " << (stunned ? "stunned" : "frozen"));
        Drive d({kOpenX, ride, 0.0f}, 0.0f, 10.0f);
        (stunned ? d.kart.stunTicks : d.kart.freezeTicks) = 5;
        d.tick(input(1.0f, 1.0f));
        CHECK(d.kart.velocity == neutral.kart.velocity);
        CHECK(d.kart.angularVelocity == neutral.kart.angularVelocity);
    }
}

TEST_CASE("from a standstill the first tick accelerates at accel0 forward and 0.6 x accel0 in reverse")
{
    const ScopedSimFpState fpState;
    const float ride = rideHeight(HandlingDef{});
    Drive forward({kOpenX, ride, 0.0f}, 0.0f, 0.0f);
    forward.tick(input(1.0f, 0.0f));
    CHECK(std::fabs(forward.kart.velocity.z - 21.0f * kDt) < 1e-3f);
    Drive reverse({kOpenX, ride, 0.0f}, 0.0f, 0.0f);
    reverse.tick(input(-1.0f, 0.0f));
    CHECK(std::fabs(reverse.kart.velocity.z + 0.6f * 21.0f * kDt) < 1e-3f);
    // Half throttle is half the acceleration.
    Drive half({kOpenX, ride, 0.0f}, 0.0f, 0.0f);
    half.tick(input(0.5f, 0.0f));
    CHECK(std::fabs(half.kart.velocity.z - (63.0f / 127.0f) * 21.0f * kDt) < 1e-3f);
}

TEST_CASE("steering: each tick closes 14/60 of the gap to the yaw rate speed / radius asks for")
{
    const ScopedSimFpState fpState;
    Drive d({kOpenX, rideHeight(HandlingDef{}), 0.0f}, 0.0f, 10.0f);
    d.tick(input(0.0f, 1.0f));
    // The table gives a radius of 5.5 m at 10 m/s. The yaw rate is then damped by 1.5 per second.
    const float target = 10.0f / 5.5f;
    const float expected = target * (14.0f / 60.0f) * (1.0f - 1.5f / 60.0f);
    CHECK(std::fabs(d.kart.angularVelocity.y - expected) < 2e-3f);
    // Full lock the other way turns the other way, by the same amount.
    Drive other({kOpenX, rideHeight(HandlingDef{}), 0.0f}, 0.0f, 10.0f);
    other.tick(input(0.0f, -1.0f));
    CHECK(std::fabs(other.kart.angularVelocity.y + expected) < 2e-3f);
}

TEST_CASE("grounded: downforce presses the kart down in proportion to its speed")
{
    const ScopedSimFpState fpState;
    // At rest the springs carry gravity exactly, so the first tick's vertical velocity is the downforce alone:
    // 0.25 m/s² per m/s of forward speed.
    Drive d({kOpenX, rideHeight(HandlingDef{}), 0.0f}, 0.0f, 20.0f);
    d.tick(input(0.0f, 0.0f));
    CHECK(std::fabs(d.kart.velocity.y + 0.25f * 20.0f * kDt) < 1e-3f);
}

TEST_CASE("grounded: the alignment stabiliser adds a righting torque to the springs'")
{
    const ScopedSimFpState fpState;
    // Rolled 4 degrees on flat ground, every wheel still within the springs' reach: the ground normal is up, so the
    // stabiliser turns the kart back by 40 rad/s² per rad of the angle between its up and the ground's, a vector of
    // length sin 4.
    const float roll = 4.0f * kr::core::kPi / 180.0f;
    auto rolled = [&](float stiffness) {
        Drive d({kOpenX, rideHeight(HandlingDef{}), 0.0f}, 0.0f, 0.0f);
        d.h.alignStiffness = stiffness;
        d.kart.orientation = rollRotation(roll);
        d.tick(input(0.0f, 0.0f));
        REQUIRE(d.scratch.wheelContacts == 4);
        return d.kart.angularVelocity.z;
    };
    float s = 0.0f;
    float c = 0.0f;
    kr::core::det::sinCos(roll, s, c);
    const float added = rolled(40.0f) - rolled(0.0f);
    // The torque acts about -z (the roll is about +z), through the damping 1 - 1.5 / 60.
    CHECK(added < 0.0f);
    CHECK(std::fabs(added + 40.0f * s * kDt * (1.0f - 1.5f * kDt)) < 5e-3f);
}

TEST_CASE("speed clamps: 40 m/s along the ground and 40 m/s falling")
{
    const ScopedSimFpState fpState;
    Drive fast({kOpenX, rideHeight(HandlingDef{}), 0.0f}, 0.0f, 60.0f);
    fast.tick(input(0.0f, 0.0f));
    CHECK(fast.planarSpeed() == doctest::Approx(40.0f).epsilon(1e-5));
    Drive falling({kOpenX, 200.0f, 0.0f}, 0.0f, 0.0f);
    falling.kart.velocity.y = -70.0f;
    falling.tick(input(0.0f, 0.0f));
    CHECK(falling.kart.velocity.y == -40.0f);
}

TEST_CASE("a boost raises the top speed the throttle works up to")
{
    const ScopedSimFpState fpState;
    const float ride = rideHeight(HandlingDef{});
    // At 22 m/s, over the top speed of 20, the throttle adds nothing; with a boost (top 25) it still accelerates.
    Drive plain({kOpenX, ride, 0.0f}, 0.0f, 22.0f);
    plain.tick(input(1.0f, 0.0f));
    CHECK(plain.speed() < 22.0f);
    Drive boosted({kOpenX, ride, 0.0f}, 0.0f, 22.0f);
    boosted.kart.boostTicks = 30;
    boosted.tick(input(1.0f, 0.0f));
    CHECK(boosted.speed() > 22.0f + 0.05f);
}

TEST_CASE("landing assist: after 6 air ticks, rebound is capped for as long as the timer runs")
{
    const ScopedSimFpState fpState;
    const float ride = rideHeight(HandlingDef{});

    // Landed after 10 ticks in the air, still moving up at 3 m/s: the timer is armed and the rebound is capped at
    // 0.5 m/s along the ground normal.
    Drive armed({kOpenX, ride, 0.0f}, 0.0f, 0.0f);
    armed.kart.flags = 0; // airborne at the start of the tick
    armed.kart.airTicks = 10;
    armed.kart.velocity.y = 3.0f;
    armed.tick(input(0.0f, 0.0f));
    CHECK(armed.scratch.wasAirborne);
    CHECK(armed.scratch.wheelContacts == 4);
    CHECK(armed.kart.landingTicks == 15);
    CHECK(armed.kart.velocity.y <= 0.5f + 1e-4f);
    CHECK(armed.kart.velocity.y > 0.4f);

    // Only 3 air ticks: no assist, the rebound stays.
    Drive brief({kOpenX, ride, 0.0f}, 0.0f, 0.0f);
    brief.kart.flags = 0;
    brief.kart.airTicks = 3;
    brief.kart.velocity.y = 3.0f;
    brief.tick(input(0.0f, 0.0f));
    CHECK(brief.kart.landingTicks == 0);
    CHECK(brief.kart.velocity.y > 2.5f);

    // A timer already running keeps capping, and is not decremented here (the timers' phase does that).
    Drive running({kOpenX, ride, 0.0f}, 0.0f, 0.0f);
    running.kart.landingTicks = 5;
    running.kart.velocity.y = 3.0f;
    running.tick(input(0.0f, 0.0f));
    CHECK(running.kart.landingTicks == 5);
    CHECK(running.kart.velocity.y <= 0.5f + 1e-4f);
}

TEST_CASE("in the air: self-righting, and a 60 degree tilt limit")
{
    const ScopedSimFpState fpState;
    const float high = 30.0f;
    // Rolled 70 degrees, 30 m up: the up vector leans to -x by sin 70. Rotating about -z brings it back, so the
    // self-righting torque turns the kart that way.
    const float roll = 70.0f * kr::core::kPi / 180.0f;
    auto rolled = [&](const HandlingDef& h, float rollRate) {
        Drive d({kOpenX, high, 0.0f}, 0.0f, 0.0f);
        d.h = h;
        d.kart.orientation = rollRotation(roll);
        d.kart.angularVelocity = {0.0f, 0.0f, rollRate};
        d.kart.flags = 0;
        d.kart.suspension.fill(0.0f);
        d.tick(input(0.0f, 0.0f));
        return d.kart.angularVelocity.z;
    };
    HandlingDef noLimit;
    noLimit.airTiltLimit = 3.0f;

    // At rest: past the limit the righting acceleration is larger than without a limit, and both turn the kart back.
    const float withLimit = rolled(HandlingDef{}, 0.0f);
    const float without = rolled(noLimit, 0.0f);
    CHECK(without < -0.1f);
    CHECK(withLimit < without - 0.1f);

    // Already rolling further out (a rate about +z raises the tilt): past the limit the outward rate is cancelled
    // outright, so the kart turns back after one tick, where the unlimited one still rolls out.
    const float outwardLimited = rolled(HandlingDef{}, 2.0f);
    const float outwardFree = rolled(noLimit, 2.0f);
    CHECK(outwardLimited < 0.0f);
    CHECK(outwardFree > 1.0f);

    // And a kart inside the limit is never touched by it: 40 degrees gives the same with and without.
    auto rolledLess = [&](const HandlingDef& h) {
        Drive d({kOpenX, high, 0.0f}, 0.0f, 0.0f);
        d.h = h;
        d.kart.orientation = rollRotation(40.0f * kr::core::kPi / 180.0f);
        d.kart.flags = 0;
        d.kart.suspension.fill(0.0f);
        d.tick(input(0.0f, 0.0f));
        return d.kart.angularVelocity.z;
    };
    CHECK(rolledLess(HandlingDef{}) == rolledLess(noLimit));
    CHECK(rolledLess(HandlingDef{}) < -0.1f);
}

TEST_CASE("the same state and input give the same bytes")
{
    const ScopedSimFpState fpState;
    auto run = [] {
        Drive d({kOpenX, rideHeight(HandlingDef{}), 0.0f}, 0.3f, 8.0f);
        for (int t = 0; t < 200; ++t) {
            d.tick(input(t % 50 < 35 ? 1.0f : -0.4f, t % 90 < 45 ? 0.7f : -0.7f));
        }
        return d;
    };
    const Drive a = run();
    const Drive b = run();
    CHECK(std::memcmp(&a.kart, &b.kart, sizeof a.kart) == 0);
    CHECK_FALSE(hasNaN(a.kart.position));
    CHECK(a.speed() > 1.0f);
    CHECK(std::fabs(upOf(a.kart).y - 1.0f) < 1e-3f);
}

TEST_CASE("neutral throttle: the kart coasts to rest and stays there")
{
    const ScopedSimFpState fpState;
    Drive d({kOpenX, rideHeight(HandlingDef{}), 0.0f}, 0.0f, 1.0f);
    for (int t = 0; t < 120; ++t) {
        d.tick(input(0.0f, 0.0f));
    }
    for (int t = 0; t < 10; ++t) {
        d.tick(input(0.0f, 0.0f));
        // min(|v| / dt, coastDecel) stops it exactly, where a plain 2 m/s² would jitter by 0.033 m/s for ever.
        CHECK(std::fabs(d.kart.velocity.z) < 1e-4f);
    }
}

TEST_CASE("the throttle brakes against the motion above 0.5 m/s and reverses below it")
{
    const ScopedSimFpState fpState;
    const float ride = rideHeight(HandlingDef{});
    Drive fast({kOpenX, ride, 0.0f}, 0.0f, 1.0f);
    fast.tick(input(-1.0f, 0.0f));
    CHECK(std::fabs(fast.kart.velocity.z - (1.0f - 30.0f / 60.0f)) < 3e-3f); // brakeDecel 30
    Drive slow({kOpenX, ride, 0.0f}, 0.0f, 0.3f);
    slow.tick(input(-1.0f, 0.0f));
    CHECK(std::fabs(slow.kart.velocity.z - (0.3f - 12.6f / 60.0f)) < 3e-3f); // 0.6 x accel0
    Drive back({kOpenX, ride, 0.0f}, 0.0f, -1.0f);
    back.tick(input(1.0f, 0.0f));
    CHECK(std::fabs(back.kart.velocity.z - (-1.0f + 30.0f / 60.0f)) < 3e-3f);
}

TEST_CASE("pull to ground: not on a kart already rising faster than 1 m/s")
{
    const ScopedSimFpState fpState;
    Drive d({kOpenX, rideHeight(HandlingDef{}) + 0.2f, 0.0f}, 0.0f, 0.0f); // near the ground, not on it
    d.kart.velocity.y = 3.0f;
    d.tick(input(0.0f, 0.0f));
    CHECK(std::fabs(d.kart.velocity.y - (3.0f - 17.1675f * kDt)) < 3e-3f); // gravity alone
}

TEST_CASE("landing: touching down drops the pitch and roll rate, and arming needs two wheels")
{
    const ScopedSimFpState fpState;
    const float ride = rideHeight(HandlingDef{});
    Drive landing({kOpenX, ride, 0.0f}, 0.0f, 0.0f);
    landing.kart.flags = 0; // airborne at the start of the tick
    landing.kart.angularVelocity = {2.0f, 0.0f, 0.0f};
    landing.tick(input(0.0f, 0.0f));
    CHECK(std::fabs(landing.kart.angularVelocity.x) < 0.3f); // 0.195 here: the stabiliser's own damping
    Drive rolling({kOpenX, ride, 0.0f}, 0.0f, 0.0f);         // already on the ground: the rate stays
    rolling.kart.angularVelocity = {2.0f, 0.0f, 0.0f};
    rolling.tick(input(0.0f, 0.0f));
    CHECK(rolling.kart.angularVelocity.x > 1.5f);

    // One wheel on the ledge's corner, after 10 air ticks: neither grounded nor air, so the assist is not armed.
    Drive one({kLedgeX0, kLedgeTop + ride, kLedgeZ1}, 0.0f, 0.0f);
    one.kart.flags = 0;
    one.kart.airTicks = 10;
    one.tick(input(0.0f, 0.0f));
    REQUIRE(one.scratch.wheelContacts == 1);
    CHECK(one.kart.landingTicks == 0);
}

TEST_CASE("landing: the rebound cap needs a wheel on the ground")
{
    const ScopedSimFpState fpState;
    Drive air({kOpenX, 30.0f, 0.0f}, 0.0f, 0.0f);
    air.kart.flags = 0;
    air.kart.landingTicks = 5;
    air.kart.velocity.y = 3.0f;
    air.tick(input(0.0f, 0.0f));
    CHECK(air.kart.velocity.y > 2.5f); // 3 - gravity; a cap would give 0.5
}

TEST_CASE("the probes cast along the kart's down, not the world's")
{
    const ScopedSimFpState fpState;
    const HandlingDef h;
    // Rolled 40 degrees about +z: wheels 0 and 2 (local -x) are the low ones, 0.4 sin 40 below the centre. A ray along
    // the kart's down meets the floor (y = 0) for the wheel sphere at (hy - r) / cos 40, not (hy - r).
    const float angle = 40.0f * kr::core::kPi / 180.0f;
    float s = 0.0f;
    float c = 0.0f;
    kr::core::det::sinCos(angle, s, c);
    Drive d({kOpenX, 0.62f, 0.0f}, 0.0f, 0.0f);
    d.kart.orientation = rollRotation(angle);
    d.kart.suspension.fill(0.0f);
    d.tick(input(0.0f, 0.0f));
    const float hy = 0.62f - 0.4f * s;
    REQUIRE(hy - h.wheelRadius < h.restLength * c);
    CHECK((d.kart.flags & kWheel0) != 0);
    CHECK(std::fabs(d.kart.suspension[0] - (h.restLength - (hy - h.wheelRadius) / c)) < 3e-3f); // 0.268, not 0.287
}
} // TEST_SUITE("sim/kart-drive")
