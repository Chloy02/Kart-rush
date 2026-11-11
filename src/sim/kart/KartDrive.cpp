// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Phases 1 and 2 of a tick (ADR-003): the four wheel probes and their springs, then the drive, steering, grip, air
// control and integration of one kart's velocity, angular velocity and orientation. Ported from S1's phaseDrive and
// probeWheel (spikes/s1/src/sim.cpp), in the same order of arithmetic, on core::Vec3 and core::Quat and with
// det::acos for the tilt limit.
//
// The phase reads only this kart's start-of-tick state and the static arena, so no kart's result depends on another's
// and the order the karts run in cannot show. It never writes the position: the chassis sweep (phase 3) moves the kart
// by the displacement left in the scratch.
//
// What a caller (the step, Task 16) must know, as Phases.hpp is frozen and cannot say it:
//  - it writes kart.landingTicks (it arms the landing assist) as well as the velocities, orientation, suspension and
//    flags; the timers' phase counts that down;
//  - it rewrites kart.flags whole (the wheel bits and kGrounded), which is what clears last tick's wall, chassis-ground
//    and bump bits before phases 3 and 4 set theirs, so it must run first, every tick;
//  - it does not skip an inactive or wrecked kart, and on a canonical empty slot it would write state into it, so the
//    caller drives live karts only.
#include "core/DetMath.hpp"
#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/Phases.hpp"
#include "sim/world/PhysicsWorld.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace kr::sim {

namespace {

using core::cross;
using core::dot;
using core::length;
using core::Quat;
using core::rotate;
using core::Vec3;

constexpr Vec3 kWorldUp{0.0f, 1.0f, 0.0f};

// A probe hit counts as ground only if its normal is this far (n . up) from sideways or downwards: a wall or an
// underside is not something a wheel stands on.
constexpr float kMinGroundNormalDot = 0.2f;
// The forward speed (m/s) past which the throttle's sign stops meaning "brake" and means "accelerate the other way".
constexpr float kBrakeSwitchSpeed = 0.5f;
// Reverse accelerates at this fraction of the forward acceleration at a standstill.
constexpr float kReverseAccelFraction = 0.6f;
// Added to the slip ratio's denominator, so a standstill has a defined (zero) slip.
constexpr float kSlipEpsilon = 1.0e-3f;
// The air tilt limit's restoring stiffness (rad/s² per rad past the limit).
constexpr float kTiltLimitStiffness = 60.0f;
// Below this length an axis is no direction, and the kart's forward stands in for it.
constexpr float kMinAxisLength = 1.0e-6f;
// The pull to the ground acts only on a kart that is not already rising faster than this (m/s).
constexpr float kPullToGroundMaxRise = 1.0f;

// The lookup of S1's curve(), over the std::array tables of HandlingDef: piecewise linear over (x, y) pairs sorted by
// x, clamped at both ends. (HandlingDef.hpp is frozen, so the overload lives here.)
template <size_t N> [[nodiscard]] float curve(const std::array<float, N>& xs, const std::array<float, N>& ys, float x)
{
    if (x <= xs[0]) {
        return ys[0];
    }
    for (size_t i = 1; i < N; ++i) {
        if (x <= xs[i]) {
            return core::lerp(ys[i - 1], ys[i], (x - xs[i - 1]) / (xs[i] - xs[i - 1]));
        }
    }
    return ys[N - 1];
}

// -1 for a negative x and +1 otherwise, zero included: S1's signf.
[[nodiscard]] constexpr float signOf(float x)
{
    return x < 0.0f ? -1.0f : 1.0f;
}

// v scaled to length 1, or `fallback` when v has no direction.
[[nodiscard]] Vec3 normalizedOr(Vec3 v, Vec3 fallback)
{
    const Vec3 n = core::normalized(v);
    return n == Vec3{} ? fallback : n;
}

// A torque in the world frame to an angular acceleration, through the diagonal inertia of the kart's body frame.
[[nodiscard]] Vec3 angularAcceleration(const HandlingDef& h, Quat q, Vec3 torqueWorld)
{
    const Vec3 local = rotate(core::conjugate(q), torqueWorld);
    return rotate(q, {local.x / h.inertiaX, local.y / h.inertiaY, local.z / h.inertiaZ});
}

// The three constants of a corner spring, per unit mass: four corners share the kart's weight, so each carries a
// quarter of ω², and the damping is a quarter of 2ζω each for the bump and the rebound stroke.
struct Springs {
    float rate, bumpDamping, reboundDamping;
};

[[nodiscard]] Springs springsOf(const HandlingDef& h)
{
    const float omega = 2.0f * core::kPi * h.springHz;
    return {0.25f * omega * omega, 0.5f * h.dampingRatio * omega, 0.5f * h.reboundRatio * omega};
}

// What one wheel's probe found: on the ground within spring reach (contact), or only near it, within the probe's
// extra length but beyond the spring's (the pull to the ground acts on that).
struct Probe {
    bool contact = false;
    bool nearGround = false; // not `near`: an empty macro in MinGW's minwindef.h
    float compression = 0.0f;
    Vec3 normal = kWorldUp;
};

// A sphere cast from the hardpoint, along the kart's down, over restLength + probeExtra. It skips every hit that starts
// overlapping (fraction 0: it has no usable distance, and the chassis sweep owns penetration), and every hit on
// something that is not ground. Whatever overlap the rail of a bridge gives a wheel on top of it is thereby ignored:
// that hit once rolled S1's kart through 102 degrees. The first hit that is left decides.
//
// backFaces is off: a wheel sees a surface only from the side its normal faces. castWheelProbe is that cast, answered
// without Jolt over flat ground (ADR-003's third cost lever): this loop reads its first hits only, which is all that
// answer lists.
[[nodiscard]] Probe probeWheel(const PhysicsWorld& world, const HandlingDef& h, Vec3 hardpoint, Vec3 up, HitList& hits,
                               StepDiagnostics& diag)
{
    const float castLength = h.restLength + h.probeExtra;
    world.castWheelProbe(hardpoint, up * -castLength, hits);
    diag.hitOverflow += static_cast<uint32_t>(hits.overflow);
    Probe probe;
    for (int i = 0; i < hits.count; ++i) {
        const QueryHit& hit = hits.hits[static_cast<size_t>(i)];
        if (hit.fraction <= 0.0f) {
            continue;
        }
        if (dot(hit.normal, up) < kMinGroundNormalDot) {
            continue;
        }
        const float distance = hit.fraction * castLength;
        probe.normal = hit.normal;
        if (distance <= h.restLength) {
            probe.contact = true;
            probe.compression = std::min(h.restLength - distance, h.maxCompression);
        } else {
            probe.nearGround = true;
        }
        break;
    }
    return probe;
}

// What the four probes add up to.
struct WheelForces {
    Vec3 accel;     // gravity and the springs' push, per unit mass
    Vec3 torque;    // the springs' moment about the centre of mass, per unit mass
    Vec3 normalSum; // the contacts' normals, summed
    int contacts = 0;
    bool nearGround = false;
    uint8_t flags = 0; // the wheel bits only
};

// Probes the four wheels in index order, sets each one's suspension compression in the kart, and sums the springs. The
// spring force is rate · compression, plus damping on the compression's speed, with the bump coefficient when the
// wheel is compressing and the rebound one when it is extending; it only ever pushes.
[[nodiscard]] WheelForces probeWheels(const PhysicsWorld& world, const HandlingDef& h, KartState& kart, Vec3 up,
                                      StepDiagnostics& diag)
{
    const Springs spring = springsOf(h);
    const std::array<float, kNumWheels> hx = {-h.hardpointX, h.hardpointX, -h.hardpointX, h.hardpointX};
    const std::array<float, kNumWheels> hz = {h.hardpointZ, h.hardpointZ, -h.hardpointZ, -h.hardpointZ};
    WheelForces total;
    total.accel = {0.0f, -h.gravity, 0.0f};
    HitList hits; // one list for the four casts: what `count` leaves out is never read
    for (size_t wheel = 0; wheel < kNumWheels; ++wheel) {
        const Vec3 hardpoint = kart.position + rotate(kart.orientation, {hx[wheel], h.hardpointY, hz[wheel]});
        const Probe probe = probeWheel(world, h, hardpoint, up, hits, diag);
        const float compression = probe.contact ? probe.compression : 0.0f;
        const float compressionSpeed = (compression - kart.suspension[wheel]) / kDt;
        float force = 0.0f;
        if (probe.contact) {
            force = spring.rate * compression +
                    (compressionSpeed > 0.0f ? spring.bumpDamping : spring.reboundDamping) * compressionSpeed;
        }
        if (force < 0.0f) {
            force = 0.0f; // springs push, never pull
        }
        const Vec3 push = up * force;
        total.accel += push;
        total.torque += cross(hardpoint - kart.position, push);
        kart.suspension[wheel] = compression;
        if (probe.contact) {
            ++total.contacts;
            total.normalSum += probe.normal;
            total.flags = static_cast<uint8_t>(total.flags | (1u << wheel));
        }
        total.nearGround = total.nearGround || probe.nearGround;
    }
    return total;
}

// What phase 2 works on: the kart's frame and its commands.
struct Frame {
    Vec3 up, forward;
    float steer, throttle;
    bool wasAirborne;
};

// The velocity, angular velocity and accelerations phase 2 builds up before integrating.
struct Motion {
    Vec3 velocity, angularVelocity;
    Vec3 accel, angAccel;
};

// Two or more wheels on the ground: the drive along the ground's plane, steering from the turn-radius table, lateral
// grip from the slip ratio, speed-proportional downforce, and the alignment stabiliser (with the landing rule that
// drops pitch and roll rate on touching down).
void driveOnGround(const HandlingDef& h, const KartState& kart, const Frame& f, Vec3 groundNormal, Motion& m)
{
    const Vec3 forwardG = normalizedOr(f.forward - groundNormal * dot(f.forward, groundNormal), f.forward);
    const Vec3 rightG = cross(groundNormal, forwardG);
    float forwardSpeed = dot(m.velocity, forwardG);

    // Throttle: the acceleration curve a(v) = accel0 (1 − (v / top)²), with the drag added back so that the kart
    // reaches top speed; the brake when the throttle opposes the motion; reverse at 0.6 × accel0 up to its cap; and
    // rolling resistance when the throttle is neutral.
    const float top = kart.boostTicks > 0 ? h.boostTopSpeed : h.topSpeed;
    float a = 0.0f;
    if (f.throttle > 0.0f) {
        if (forwardSpeed < -kBrakeSwitchSpeed) {
            a = h.brakeDecel * f.throttle;
        } else if (forwardSpeed < top) {
            const float r = forwardSpeed / top;
            a = f.throttle * (h.accel0 * (1.0f - r * r) + h.dragCoeff * forwardSpeed * forwardSpeed);
        }
    } else if (f.throttle < 0.0f) {
        const float reverseTop = h.reverseFrac * h.topSpeed;
        if (forwardSpeed > kBrakeSwitchSpeed) {
            a = h.brakeDecel * f.throttle;
        } else if (forwardSpeed > -reverseTop) {
            const float r = forwardSpeed / reverseTop;
            a = f.throttle *
                (kReverseAccelFraction * h.accel0 * (1.0f - r * r) + h.dragCoeff * forwardSpeed * forwardSpeed);
        }
    } else {
        a = -signOf(forwardSpeed) * std::min(std::fabs(forwardSpeed) / kDt, h.coastDecel);
    }
    m.velocity += forwardG * (a * kDt);

    // Steering: the yaw rate approaches steer · speed / radius, with the radius from the speed's table.
    const float radius = curve(h.steerSpeeds, h.steerRadius, std::fabs(forwardSpeed));
    const float yawTarget = f.steer * forwardSpeed / radius;
    const float yawNow = dot(m.angularVelocity, groundNormal);
    const float yawNew = yawNow + (yawTarget - yawNow) * std::min(1.0f, h.steerResponse * kDt);
    m.angularVelocity += groundNormal * (yawNew - yawNow);

    // Lateral grip, from the slip ratio side / (side + forward); tapping the throttle keeps more of it.
    forwardSpeed = dot(m.velocity, forwardG);
    const float sideSpeed = dot(m.velocity, rightG);
    const float slip = std::fabs(sideSpeed) / (std::fabs(sideSpeed) + std::fabs(forwardSpeed) + kSlipEpsilon);
    const float grip = curve(h.slipX, h.gripY, slip) * (1.0f - h.throttleGripLoss * std::max(f.throttle, 0.0f));
    const float lateralChange = std::min(std::fabs(sideSpeed), grip * h.maxLateralAccel * kDt);
    m.velocity -= rightG * (signOf(sideSpeed) * lateralChange);

    m.accel -= groundNormal * (h.downforce * std::fabs(forwardSpeed));

    // The ground alignment stabiliser, and forgiving landings: touching down keeps only landingKeep of the pitch and
    // roll rate.
    const Vec3 pitchRollRate = m.angularVelocity - groundNormal * dot(m.angularVelocity, groundNormal);
    m.angAccel += cross(f.up, groundNormal) * h.alignStiffness - pitchRollRate * h.alignDamping;
    if (f.wasAirborne) {
        m.angularVelocity = groundNormal * dot(m.angularVelocity, groundNormal) + pitchRollRate * h.landingKeep;
    }
}

// No wheel on the ground: self-righting towards the world's up, the 60 degree pitch and roll limit, and the pull to the
// ground for a kart that is near it.
void flyFree(const HandlingDef& h, const Frame& f, bool nearGround, Motion& m)
{
    const Vec3 axis = cross(f.up, kWorldUp);
    const Vec3 pitchRollRate = m.angularVelocity - kWorldUp * dot(m.angularVelocity, kWorldUp);
    m.angAccel += axis * h.airRightStiffness - pitchRollRate * h.airRightDamping;
    const float tilt = core::det::acos(core::clamp(dot(f.up, kWorldUp), -1.0f, 1.0f));
    if (tilt > h.airTiltLimit) {
        const float axisLength = length(axis);
        const Vec3 unitAxis = axisLength > kMinAxisLength ? axis / axisLength : f.forward;
        const float increasing = -dot(m.angularVelocity, unitAxis); // a rotation about -axis increases the tilt
        if (increasing > 0.0f) {
            m.angularVelocity += unitAxis * increasing;
        }
        m.angAccel += unitAxis * ((tilt - h.airTiltLimit) * kTiltLimitStiffness);
    }
    if (nearGround && m.velocity.y < kPullToGroundMaxRise) {
        m.accel -= kWorldUp * h.pullToGround;
    }
}

} // namespace

void driveKart(const PhysicsWorld& world, const HandlingDef& h, KartState& kart, InputCmd cmd, KartScratch& scratch,
               StepDiagnostics& diag)
{
    assert(core::simFpStateActive());
    scratch.startPosition = kart.position;
    const bool canDrive = kart.stunTicks == 0 && kart.freezeTicks == 0;
    Frame frame;
    frame.up = rotate(kart.orientation, kWorldUp);
    frame.forward = rotate(kart.orientation, {0.0f, 0.0f, 1.0f});
    frame.steer = canDrive ? static_cast<float>(cmd.steer) / 127.0f : 0.0f;
    frame.throttle = canDrive ? static_cast<float>(cmd.throttle) / 127.0f : 0.0f;
    frame.wasAirborne = (kart.flags & (kWheel0 | kWheel1 | kWheel2 | kWheel3)) == 0;
    scratch.wasAirborne = frame.wasAirborne;

    const WheelForces wheels = probeWheels(world, h, kart, frame.up, diag);
    const Vec3 groundNormal = wheels.contacts > 0 ? core::normalized(wheels.normalSum) : kWorldUp;
    uint8_t flags = wheels.flags;

    Motion m{kart.velocity, kart.angularVelocity, wheels.accel, {}};
    if (wheels.contacts >= 2) {
        flags = static_cast<uint8_t>(flags | kGrounded);
        driveOnGround(h, kart, frame, groundNormal, m);
    } else if (wheels.contacts == 0) {
        flyFree(h, frame, wheels.nearGround, m);
    }

    // Integrate, semi-implicit Euler: the velocity first, then the drag, then the angular velocity and its damping.
    m.velocity += m.accel * kDt;
    m.velocity -= m.velocity * (length(m.velocity) * h.dragCoeff * kDt);
    m.angularVelocity += (angularAcceleration(h, kart.orientation, wheels.torque) + m.angAccel) * kDt;
    m.angularVelocity *= (1.0f - h.angularDamping * kDt);

    // Forgiving landing: after real airtime, cap the rebound along the ground normal for a moment. The timer itself is
    // counted down in the timers' phase.
    if (wheels.contacts >= 2 && frame.wasAirborne && static_cast<int32_t>(kart.airTicks) >= h.landingMinAirTicks) {
        kart.landingTicks = static_cast<uint16_t>(std::clamp<int32_t>(h.landingAssistTicks, 0, UINT16_MAX));
    }
    if (kart.landingTicks > 0 && wheels.contacts > 0) {
        const float rebound = dot(m.velocity, groundNormal);
        if (rebound > h.landingMaxRebound) {
            m.velocity -= groundNormal * (rebound - h.landingMaxRebound);
        }
    }

    // The planar and fall clamps, then the orientation: q + ½ dt · (ω, 0) q, normalised.
    const Vec3 planar{m.velocity.x, 0.0f, m.velocity.z};
    const float planarSpeed = length(planar);
    if (planarSpeed > h.hardSpeedClamp) {
        m.velocity = planar * (h.hardSpeedClamp / planarSpeed) + Vec3{0.0f, m.velocity.y, 0.0f};
    }
    if (m.velocity.y < -h.maxFallSpeed) {
        m.velocity.y = -h.maxFallSpeed;
    }
    const Quat q = kart.orientation;
    const Quat change = Quat{m.angularVelocity.x, m.angularVelocity.y, m.angularVelocity.z, 0.0f} * q;
    const float half = 0.5f * kDt;
    kart.orientation = core::normalized(
        Quat{q.x + change.x * half, q.y + change.y * half, q.z + change.z * half, q.w + change.w * half});

    kart.velocity = m.velocity;
    kart.angularVelocity = m.angularVelocity;
    kart.flags = flags;
    scratch.displacement = m.velocity * kDt;
    scratch.wheelContacts = static_cast<uint8_t>(wheels.contacts);
}

} // namespace kr::sim
