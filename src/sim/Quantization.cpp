// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Ported field by field from spike S1's quant.cpp (spikes/s1/src/quant.cpp), with the state types of Task 1a and three
// changes: entity velocity at 1/256 m/s, rounding that is exact where S1's float sum was not, and no undefined
// conversion for a NaN or an out-of-range float.
#include "sim/Quantization.hpp"

#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>

namespace kr::sim {

namespace {

constexpr float kInvSqrt2 = 0.70710678118654752f;
constexpr float kRotationSpan = 2.0f * kInvSqrt2; // a stored rotation component lies in [-1/sqrt 2, 1/sqrt 2]
constexpr float kRotationSteps = 1023.0f;         // 10 bits: codes 0 to 1023

// floor(x + 0.5): halves round up, -0.5 to 0 and -1.5 to -1. It is done as a floor and a comparison of the fraction,
// because x + 0.5f in float arithmetic can round up to a whole number for an x just below a half (0.49999997f + 0.5f is
// 1.0f), which would put the error above half a step. The fraction x - floor(x) is not always exact (for a small
// negative x, 1 - 0.1f rounds), but 0.5 is representable and rounding cannot cross it, so the comparison against 0.5
// is still exact and this is the true rounding.
//
// A NaN gives 0 and a value outside int32's range saturates, because the conversion of such a float is undefined and a
// peer that fed us corrupt state must still get the same code on every platform.
[[nodiscard]] int32_t roundHalfUp(float x)
{
    if (std::isnan(x)) {
        return 0;
    }
    if (x >= 2147483648.0f) {
        return std::numeric_limits<int32_t>::max();
    }
    if (x < -2147483648.0f) {
        return std::numeric_limits<int32_t>::min();
    }
    int32_t whole = static_cast<int32_t>(x); // toward zero, so a negative fraction needs the step below
    if (static_cast<float>(whole) > x) {
        --whole;
    }
    return x - static_cast<float>(whole) >= 0.5f ? whole + 1 : whole;
}

[[nodiscard]] int16_t signedCode(float v, float scale)
{
    const int32_t code = roundHalfUp(v * scale);
    return static_cast<int16_t>(std::clamp(code, -kQuantizedVelocityMax, kQuantizedVelocityMax));
}

[[nodiscard]] uint16_t unsignedCode(float v, float scale)
{
    return static_cast<uint16_t>(std::clamp(roundHalfUp(v * scale), 0, int32_t{65535}));
}

[[nodiscard]] std::array<int32_t, 3> positionCodes(core::Vec3 p)
{
    return {roundHalfUp(p.x * kPositionScale), roundHalfUp(p.y * kPositionScale), roundHalfUp(p.z * kPositionScale)};
}

[[nodiscard]] std::array<int16_t, 3> velocityCodes(core::Vec3 v, float scale)
{
    return {signedCode(v.x, scale), signedCode(v.y, scale), signedCode(v.z, scale)};
}

// A code over a power of two is exact in a float, so decoding never adds an error of its own.
[[nodiscard]] float decoded(int32_t code, float scale)
{
    return static_cast<float>(code) / scale;
}

[[nodiscard]] core::Vec3 positionFromCodes(const std::array<int32_t, 3>& c)
{
    return {decoded(c[0], kPositionScale), decoded(c[1], kPositionScale), decoded(c[2], kPositionScale)};
}

[[nodiscard]] core::Vec3 velocityFromCodes(const std::array<int16_t, 3>& c, float scale)
{
    return {decoded(c[0], scale), decoded(c[1], scale), decoded(c[2], scale)};
}

[[nodiscard]] QuantizedKart quantizeKart(const KartState& k)
{
    QuantizedKart q;
    if (k.active == 0) {
        return q;
    }
    q.position = positionCodes(k.position);
    q.orientation = packQuat(k.orientation);
    q.velocity = velocityCodes(k.velocity, kKartVelocityScale);
    q.angularVelocity = velocityCodes(k.angularVelocity, kAngularVelocityScale);
    for (size_t i = 0; i < k.suspension.size(); ++i) {
        q.suspension[i] = unsignedCode(k.suspension[i], kSuspensionScale);
    }
    q.lastAttackTick = k.lastAttackTick;
    q.boostTicks = k.boostTicks, q.stunTicks = k.stunTicks, q.freezeTicks = k.freezeTicks;
    q.invulnTicks = k.invulnTicks, q.respawnTicks = k.respawnTicks;
    q.airTicks = k.airTicks, q.wallTicks = k.wallTicks, q.landingTicks = k.landingTicks;
    q.charge = k.charge, q.weaponCooldown = k.weaponCooldown;
    q.flags = k.flags, q.health = k.health, q.weapon = k.weapon, q.ammo = k.ammo;
    q.lastAttacker = k.lastAttacker;
    q.life = static_cast<uint8_t>(k.life), q.surface = k.surface, q.active = k.active;
    return q;
}

// k is all-zero bytes when this is called, and an empty slot is left that way.
void dequantizeKart(const QuantizedKart& q, KartState& k)
{
    if (q.active == 0) {
        return;
    }
    k.position = positionFromCodes(q.position);
    k.orientation = unpackQuat(q.orientation);
    k.velocity = velocityFromCodes(q.velocity, kKartVelocityScale);
    k.angularVelocity = velocityFromCodes(q.angularVelocity, kAngularVelocityScale);
    for (size_t i = 0; i < k.suspension.size(); ++i) {
        k.suspension[i] = decoded(q.suspension[i], kSuspensionScale);
    }
    k.lastAttackTick = q.lastAttackTick;
    k.boostTicks = q.boostTicks, k.stunTicks = q.stunTicks, k.freezeTicks = q.freezeTicks;
    k.invulnTicks = q.invulnTicks, k.respawnTicks = q.respawnTicks;
    k.airTicks = q.airTicks, k.wallTicks = q.wallTicks, k.landingTicks = q.landingTicks;
    k.charge = q.charge, k.weaponCooldown = q.weaponCooldown;
    k.flags = q.flags, k.health = q.health, k.weapon = q.weapon, k.ammo = q.ammo;
    k.lastAttacker = q.lastAttacker;
    k.life = static_cast<LifeState>(q.life), k.surface = q.surface, k.active = q.active;
}

[[nodiscard]] QuantizedEntity quantizeEntity(const EntityState& e)
{
    QuantizedEntity q;
    q.position = positionCodes(e.position);
    q.velocity = velocityCodes(e.velocity, kEntityVelocityScale);
    q.id = e.id, q.spawnTick = e.spawnTick;
    q.ticksLeft = e.ticksLeft, q.aux = e.aux;
    q.kind = static_cast<uint8_t>(e.kind), q.ownerSeat = e.ownerSeat, q.bounces = e.bounces, q.flags = e.flags;
    return q;
}

void dequantizeEntity(const QuantizedEntity& q, EntityState& e)
{
    e.position = positionFromCodes(q.position);
    e.velocity = velocityFromCodes(q.velocity, kEntityVelocityScale);
    e.id = q.id, e.spawnTick = q.spawnTick;
    e.ticksLeft = q.ticksLeft, e.aux = q.aux;
    e.kind = static_cast<EntityKind>(q.kind), e.ownerSeat = q.ownerSeat, e.bounces = q.bounces, e.flags = q.flags;
}

// The slots a world's entityCount covers. A count above kMaxEntities is corrupt; it is carried through as it is (a
// decoder rejects it) but never indexes past the table.
[[nodiscard]] size_t liveEntities(uint32_t entityCount)
{
    return std::min<size_t>(entityCount, kMaxEntities);
}

} // namespace

uint32_t packQuat(core::Quat q)
{
    const core::ScopedSimFpState fpState;
    const std::array<float, 4> c{q.x, q.y, q.z, q.w};
    size_t dropped = 0; // the first of the largest: a tie goes to the lowest index
    for (size_t i = 1; i < c.size(); ++i) {
        if (std::fabs(c[i]) > std::fabs(c[dropped])) {
            dropped = i;
        }
    }
    const float sign = c[dropped] < 0.0f ? -1.0f : 1.0f; // q and -q are one rotation: keep the dropped one positive
    uint32_t packed = static_cast<uint32_t>(dropped) << 30;
    int shift = 20;
    for (size_t i = 0; i < c.size(); ++i) {
        if (i == dropped) {
            continue;
        }
        const float v = core::clamp(c[i] * sign, -kInvSqrt2, kInvSqrt2);
        const int32_t code = std::clamp(roundHalfUp((v + kInvSqrt2) / kRotationSpan * kRotationSteps), 0, 1023);
        packed |= static_cast<uint32_t>(code) << shift;
        shift -= 10;
    }
    return packed;
}

core::Quat unpackQuat(uint32_t packed)
{
    const core::ScopedSimFpState fpState;
    const auto dropped = static_cast<size_t>(packed >> 30);
    std::array<float, 4> c{};
    float sumOfSquares = 0.0f;
    int shift = 20;
    for (size_t i = 0; i < c.size(); ++i) {
        if (i == dropped) {
            continue;
        }
        const float code = static_cast<float>((packed >> shift) & 1023u);
        c[i] = code / kRotationSteps * kRotationSpan - kInvSqrt2;
        sumOfSquares += c[i] * c[i];
        shift -= 10;
    }
    // The three kept components can add up to more than 1 (a hostile code, or rounding): the dropped one is then 0, and
    // normalising scales the rest.
    c[dropped] = std::sqrt(std::max(0.0f, 1.0f - sumOfSquares));
    return core::normalized(core::Quat{c[0], c[1], c[2], c[3]});
}

QuantizedWorld quantize(const WorldState& w)
{
    const core::ScopedSimFpState fpState;
    QuantizedWorld q;
    q.tick = w.tick;
    q.entityCount = w.entityCount;
    q.rngState = w.rngState, q.rngInc = w.rngInc;
    for (size_t i = 0; i < kMaxKarts; ++i) {
        q.karts[i] = quantizeKart(w.karts[i]);
    }
    for (size_t i = 0; i < liveEntities(w.entityCount); ++i) {
        q.entities[i] = quantizeEntity(w.entities[i]);
    }
    // Only the upper triangle is carried and dequantize writes both halves back, so a sim that wrote one half only (or
    // a diagonal) would be silently made symmetric at the first snapshot tick. The asserts catch it in the Debug build.
    size_t pair = 0;
    for (size_t i = 0; i < kMaxKarts; ++i) {
        assert(w.pairCooldown[i][i] == 0);
        for (size_t j = i + 1; j < kMaxKarts; ++j) {
            assert(w.pairCooldown[i][j] == w.pairCooldown[j][i]);
            q.pairCooldown[pair++] = w.pairCooldown[i][j];
        }
    }
    q.match = w.match;
    return q;
}

void dequantize(const QuantizedWorld& q, WorldState& out)
{
    const core::ScopedSimFpState fpState;
    // Zero first, so that no byte of out keeps what it held, and the empty kart seats and entity slots are already in
    // their canonical form: the helpers below write only what is live. The cast to void* says the class is bypassed on
    // purpose, which it may be, as WorldState is trivially copyable (and quiets GCC's -Wclass-memaccess).
    std::memset(static_cast<void*>(&out), 0, sizeof out);
    out.tick = q.tick;
    out.entityCount = q.entityCount;
    out.rngState = q.rngState, out.rngInc = q.rngInc;
    for (size_t i = 0; i < kMaxKarts; ++i) {
        dequantizeKart(q.karts[i], out.karts[i]);
    }
    for (size_t i = 0; i < liveEntities(q.entityCount); ++i) {
        dequantizeEntity(q.entities[i], out.entities[i]);
    }
    size_t pair = 0;
    for (size_t i = 0; i < kMaxKarts; ++i) {
        for (size_t j = i + 1; j < kMaxKarts; ++j) {
            out.pairCooldown[i][j] = out.pairCooldown[j][i] = q.pairCooldown[pair++];
        }
    }
    out.match = q.match;
}

void applyQuantization(WorldState& w)
{
    const core::ScopedSimFpState fpState;
    dequantize(quantize(w), w);
}

} // namespace kr::sim
