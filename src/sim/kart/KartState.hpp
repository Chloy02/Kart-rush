// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// One kart's simulation state: ADR-003's field list, as plain fixed-width data that rollback copies and the state hash
// reads (ADR-002 rule 1). The helpers below place a kart and clear its slot.
#pragma once

#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/SimTypes.hpp"
#include "sim/kart/HandlingDef.hpp"

#include <array>
#include <cstdint>
#include <type_traits>

namespace kr::sim {

enum class LifeState : uint8_t { Driving = 0, Wrecked = 1 };

// KartState::flags. Wheel i in contact is bit i; kGrounded means at least two wheels are.
enum KartFlag : uint8_t {
    kWheel0 = 1,
    kWheel1 = 2,
    kWheel2 = 4,
    kWheel3 = 8,
    kGrounded = 16,
    kWallContact = 32,   // the chassis touched a wall this tick
    kChassisGround = 64, // the chassis bottomed out on a non-wall surface (floor or ceiling) this tick
    kBumped = 128,       // the kart received a bump from another kart this tick
};

inline constexpr uint8_t kMaxHealth = 100;

// No default member initialisers of its own, on purpose: a kart is made by placeKart (an active one) or by clearKart
// (the canonical inactive one, all-zero bytes, even the quaternion: 0, 0, 0, 0). A value-initialised KartState{} is
// neither, as Quat's own initialiser makes it the identity.
struct KartState {
    core::Vec3 position; // the chassis centre, world (m)
    core::Quat orientation;
    core::Vec3 velocity;                      // m/s
    core::Vec3 angularVelocity;               // rad/s, world frame
    std::array<float, kNumWheels> suspension; // each wheel's compression at the end of the last tick (m)
    uint32_t lastAttackTick;
    uint16_t boostTicks, stunTicks, freezeTicks, invulnTicks, respawnTicks;
    uint16_t airTicks, wallTicks, landingTicks, charge, weaponCooldown;
    uint8_t flags, health, weapon, ammo; // flags: KartFlag bits
    int8_t lastAttacker;                 // a seat, or -1 for none (in an active kart); 0 in a cleared one
    LifeState life;
    uint8_t surface, active; // active: the seat is occupied
};
static_assert(sizeof(KartState) == 100 && std::is_trivially_copyable_v<KartState>);

// All-zero bytes: the canonical inactive kart, so that equal worlds serialise to equal bytes.
void clearKart(KartState& k);

// The suspension compression at rest on flat ground: gravity / (4 · ¼(2π · springHz)²), the weight per unit mass shared
// by four corner springs of rate ¼ω² each. Like the next two, it computes in the simulation's floating-point state
// whatever the caller's, because what it returns becomes sim state.
[[nodiscard]] float restCompression(const HandlingDef& h);

// The chassis centre's height above flat ground at rest: restLength + wheelRadius − restCompression − hardpointY,
// about 0.60 m (ADR-003). A kart is placed at a spawn point's ground + rideHeight.
[[nodiscard]] float rideHeight(const HandlingDef& h);

// A rotation by yawRad about +Y, made with det::sinCos. The kart's forward is its local +Z, so a kart with this
// orientation faces (sin yaw, 0, cos yaw).
[[nodiscard]] core::Quat yawRotation(float yawRad);

// S1's placeKart: clearKart, then the pose, velocity = forward × speed, every wheel at restCompression, all four wheels
// and kGrounded set, full health, lastAttacker = -1 (none), Driving and active. Pins the simulation's MXCSR for its
// duration (ADR-002 rule 4).
void placeKart(KartState& k, const HandlingDef& h, core::Vec3 position, float yawRad, float speed,
               uint16_t boostTicks = 0);

} // namespace kr::sim
