// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/kart/KartState.hpp"

#include "core/DetMath.hpp"
#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"

#include <cstring>

namespace kr::sim {

void clearKart(KartState& k)
{
    // Bytes, not KartState{}: that one's quaternion is the identity. The cast to void* says the class is bypassed
    // on purpose, which it may be, as KartState is trivially copyable (and quiets GCC's -Wclass-memaccess).
    std::memset(static_cast<void*>(&k), 0, sizeof k);
}

float restCompression(const HandlingDef& h)
{
    // A helper rather than an entry point, but what it returns becomes sim state, so it rounds the same way whatever
    // the caller's MXCSR is.
    const core::ScopedSimFpState fpState;
    const float omega = 2.0f * core::kPi * h.springHz;
    const float springRate = 0.25f * omega * omega; // per corner and per unit mass
    return h.gravity / (4.0f * springRate);
}

float rideHeight(const HandlingDef& h)
{
    const core::ScopedSimFpState fpState;
    return h.restLength + h.wheelRadius - restCompression(h) - h.hardpointY;
}

core::Quat yawRotation(float yawRad)
{
    const core::ScopedSimFpState fpState;
    float s = 0.0f;
    float c = 0.0f;
    core::det::sinCos(0.5f * yawRad, s, c);
    return {0.0f, s, 0.0f, c};
}

void placeKart(KartState& k, const HandlingDef& h, core::Vec3 position, float yawRad, float speed, uint16_t boostTicks)
{
    const core::ScopedSimFpState fpState;
    clearKart(k);
    k.position = position;
    k.orientation = yawRotation(yawRad);
    const core::Vec3 forward = core::rotate(k.orientation, core::Vec3{0.0f, 0.0f, 1.0f});
    k.velocity = forward * speed;
    k.suspension.fill(restCompression(h));
    k.boostTicks = boostTicks;
    k.flags = static_cast<uint8_t>(kWheel0 | kWheel1 | kWheel2 | kWheel3 | kGrounded);
    k.health = kMaxHealth;
    k.lastAttacker = -1;
    k.life = LifeState::Driving;
    k.active = 1;
}

} // namespace kr::sim
