// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// How a kart drives: one table of numbers, data rather than code (ADR-003). The fields and their values are spike S1's
// (spikes/s1/src/state.h), minus the three that configured Jolt's CharacterVirtual, which M1 does not use: the chassis
// sweep is our own (ADR-003 phase 3). ADR-003 gives the speeds, the suspension, the chassis, the grip curve, the
// landing assist, the bumps and the walls; the rest are the starting values S1 tuned.
//
// Units are SI: metres, seconds, m/s and m/s², radians unless a name says otherwise.
#pragma once

#include <array>
#include <cstdint>

namespace kr::sim {

struct HandlingDef {
    // Speed
    float topSpeed = 20.0f;        // m/s
    float boostTopSpeed = 25.0f;   // with a boost
    float reverseFrac = 0.6f;      // the reverse cap, as a fraction of topSpeed
    float accel0 = 21.0f;          // m/s² at a standstill: a(v) = accel0 · (1 − (v / top)²), 0 to 95% in about 1.75 s
    float brakeDecel = 30.0f;      // m/s²
    float coastDecel = 2.0f;       // m/s², rolling resistance
    float dragCoeff = 0.0075f;     // a = c · v² (3 m/s² at 20 m/s), which the drive makes up for below top speed
    float hardSpeedClamp = 40.0f;  // m/s, a planar safety clamp at twice topSpeed
    float maxFallSpeed = 40.0f;    // m/s
    float gravity = 9.81f * 1.75f; // m/s²; ADR-003: 1.5 to 2 times Earth's

    // Suspension (ADR-003: 2 to 4 Hz, damping ratio 0.5 to 0.8)
    float springHz = 3.0f;
    float dampingRatio = 0.7f; // the bump (compression) stroke
    float reboundRatio = 0.7f; // the rebound (extension) stroke
    float restLength = 0.35f;  // hardpoint to wheel centre at full extension
    float wheelRadius = 0.30f;
    float maxCompression = 0.30f;
    float hardpointX = 0.40f, hardpointY = 0.0f, hardpointZ = 0.70f; // must lie inside the chassis capsule
    float probeExtra = 0.60f;                                        // extra probe length, for the pull to the ground

    // Chassis: a capsule along local Z; the inertia is per unit mass (a 1.2 × 0.5 × 2.0 m box)
    float chassisRadius = 0.45f;
    float chassisHalfLen = 0.55f; // half the capsule's segment: 2.0 m long in all
    float inertiaX = 0.354f, inertiaY = 0.453f, inertiaZ = 0.141f;

    // Steering: the turn radius (m) by |forward speed| (m/s), starting from SuperTuxKart-like values
    std::array<float, 6> steerSpeeds = {0.0f, 5.0f, 10.0f, 15.0f, 20.0f, 25.0f};
    std::array<float, 6> steerRadius = {2.5f, 3.5f, 5.5f, 8.0f, 10.5f, 13.5f};
    float steerResponse = 14.0f; // 1/s, the rate at which the yaw rate approaches its target

    // Lateral grip over the slip ratio side / (side + forward) (Rocket League's formula)
    std::array<float, 5> slipX = {0.0f, 0.15f, 0.35f, 0.6f, 1.0f};
    std::array<float, 5> gripY = {1.0f, 0.95f, 0.70f, 0.45f, 0.35f};
    float maxLateralAccel = 34.0f;  // m/s² at grip 1.0
    float throttleGripLoss = 0.25f; // grip × (1 − loss · throttle): rewards tapping the throttle
    float downforce = 0.25f;        // m/s² per m/s of forward speed, while grounded

    // Ground alignment and air control
    float alignStiffness = 40.0f; // rad/s² per rad, while grounded (on top of the springs)
    float alignDamping = 6.0f;
    float airRightStiffness = 18.0f; // self-righting in the air
    float airRightDamping = 3.0f;
    float airTiltLimit = 1.0472f;    // rad: 60° of pitch or roll in the air
    float pullToGround = 14.0f;      // m/s², when barely airborne (the ground within probeExtra)
    float angularDamping = 1.5f;     // 1/s
    float landingKeep = 0.0f;        // the fraction of the pitch and roll rate kept on landing (forgiving landings)
    int32_t landingMinAirTicks = 6;  // the airtime that arms the landing assist
    int32_t landingAssistTicks = 15; // 0.25 s of capping the rebound speed along the ground normal
    float landingMaxRebound = 0.5f;  // m/s

    // Walls: no tangential friction, a small speed penalty, a push away
    float wallPenalty = 0.10f;  // tangential speed lost per hard impact (scaled by impact speed / 10)
    float wallPushAway = 0.15f; // m/s of push per m/s of impact speed
    float wallPushMax = 2.0f;   // m/s

    // Kart against kart
    int32_t jacobiIterations = 4;
    float bumpMinClosing = 1.5f;    // m/s
    int32_t bumpCooldownTicks = 15; // 0.25 s
    float bumpKickBase = 2.0f;      // m/s added along the horizontal normal, split between the two karts
    float bumpKickGain = 0.10f;     // m/s per m/s of closing speed
    float bumpKickMax = 5.0f;       // m/s
    float restitutionLow = 0.55f;   // at a closing speed of restitutionV0 or less
    float restitutionHigh = 0.10f;  // at restitutionV1 or more
    float restitutionV0 = 4.0f;     // m/s
    float restitutionV1 = 30.0f;    // m/s
    float separationSlop = 0.002f;  // m

    // Entities
    float projectileGravity = 0.0f;
};

} // namespace kr::sim
