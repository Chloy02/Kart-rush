// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Quantisation: the world as the integers a snapshot carries (spike S1's scales). Both sides apply it at every snapshot
// tick, so the server and a client that restored the snapshot continue from the same bits (ADR-004). It lives in
// kr_sim because every float it produces becomes sim state, and kr_sim is where the build forbids contraction and the
// maths gate watches; kr_net only moves the integers.
//
// Quantise once per snapshot tick. quantize(dequantize(q)) is not always q: a kart's rotation is stored as its three
// smallest components, and the decoded rotation of a kart whose two largest components are nearly equal in size (yaw
// +-90 degrees is the exact tie, but any near-tie within about a code step does it) can pick the other one as the
// largest, so another code. A state that was restored from a snapshot is therefore already quantised, and must not be
// quantised again.
//
// Canonical empty slots: an inactive kart quantises to all-zero, and so does every entity slot at or beyond
// entityCount. dequantize turns them back into all-zero bytes, so the zero forms survive a round trip.
#pragma once

#include "core/Quat.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"

#include <array>
#include <cstdint>
#include <type_traits>

namespace kr::sim {

// Codes per unit. A 16-bit velocity code saturates at +-kQuantizedVelocityMax rather than wrapping: +-64 m/s for a kart
// (a kart's top speed is 20 m/s, 25 boosting), +-128 m/s for an entity (a rocket fired from a kart at full speed).
inline constexpr float kPositionScale = 1024.0f;        // 1/1024 m
inline constexpr float kKartVelocityScale = 512.0f;     // 1/512 m/s
inline constexpr float kAngularVelocityScale = 512.0f;  // 1/512 rad/s
inline constexpr float kSuspensionScale = 4096.0f;      // 1/4096 m
inline constexpr float kEntityVelocityScale = 256.0f;   // 1/256 m/s
inline constexpr int32_t kQuantizedVelocityMax = 32767; // symmetric: -32768 is never produced

// One kart. active == 0 is an empty slot, whatever the other fields hold: dequantize makes it all-zero bytes.
struct QuantizedKart {
    std::array<int32_t, 3> position{};                    // 1/1024 m
    uint32_t orientation = 0;                             // smallest three: a 2-bit index, then 3 x 10 bits (packQuat)
    std::array<int16_t, 3> velocity{}, angularVelocity{}; // 1/512 m/s and 1/512 rad/s, saturating
    std::array<uint16_t, 4> suspension{};                 // 1/4096 m, saturating
    uint32_t lastAttackTick = 0;
    uint16_t boostTicks = 0, stunTicks = 0, freezeTicks = 0, invulnTicks = 0, respawnTicks = 0;
    uint16_t airTicks = 0, wallTicks = 0, landingTicks = 0, charge = 0, weaponCooldown = 0;
    uint8_t flags = 0, health = 0, weapon = 0, ammo = 0;
    int8_t lastAttacker = 0;
    uint8_t life = 0, surface = 0, active = 0;
    friend bool operator==(const QuantizedKart&, const QuantizedKart&) = default;
};

// One entity slot. A slot at or beyond QuantizedWorld::entityCount is all-zero.
struct QuantizedEntity {
    std::array<int32_t, 3> position{}; // 1/1024 m
    std::array<int16_t, 3> velocity{}; // 1/256 m/s, +-128 m/s, saturating
    uint32_t id = 0, spawnTick = 0;
    uint16_t ticksLeft = 0, aux = 0;
    uint8_t kind = 0, ownerSeat = 0, bounces = 0, flags = 0;
    friend bool operator==(const QuantizedEntity&, const QuantizedEntity&) = default;
};

inline constexpr int kPairCooldownCount = kMaxKarts * (kMaxKarts - 1) / 2; // 28

struct QuantizedWorld {
    Tick tick = 0;
    uint32_t entityCount = 0;
    uint64_t rngState = 0, rngInc = 0;
    std::array<QuantizedKart, kMaxKarts> karts{};
    std::array<QuantizedEntity, kMaxEntities> entities{};
    // The pairs i < j in the order (0,1), (0,2) ... (0,7), (1,2) ... (6,7). The live matrix is symmetric, so one half
    // carries it all; dequantize writes both halves and a zero diagonal.
    std::array<uint8_t, kPairCooldownCount> pairCooldown{};
    MatchState match{}; // M3 (D2): integers already, copied as they are
    friend bool operator==(const QuantizedWorld&, const QuantizedWorld&) = default;
};
static_assert(std::is_trivially_copyable_v<QuantizedKart> && std::is_trivially_copyable_v<QuantizedEntity> &&
              std::is_trivially_copyable_v<QuantizedWorld>);

// Every integer field is copied exactly (the RNG words, the tick and M3's match block too); positions, velocities and
// suspensions round half up to their codes, a velocity or suspension beyond its range saturates, and a rotation is
// packed by packQuat. A NaN becomes code 0, which no valid state holds, so that a corrupt one still quantises the same
// on every peer. Inactive karts and slots at or beyond entityCount (clamped to kMaxEntities) quantise to all-zero. Pins
// the simulation's MXCSR for its duration (ADR-002 rule 4).
[[nodiscard]] QuantizedWorld quantize(const WorldState& w);

// Writes every byte of out: a kart whose active is 0 and an entity slot at or beyond q.entityCount become all-zero
// bytes (so an out holding anything, even poison, ends up canonical). It does not validate q: a decoder rejects what it
// cannot accept (an entityCount above kMaxEntities, an unknown entity kind, an even rngInc) before it gets here. Pins
// MXCSR.
void dequantize(const QuantizedWorld& q, WorldState& out);

// w = dequantize(quantize(w)): what the server and every client do to their live state at each snapshot tick, so that
// both continue from the same bits (the both-sides rule, ADR-004). Not idempotent in general; see the top of this file.
void applyQuantization(WorldState& w);

// Smallest three: the index of the component largest in size (the first one on a tie), then the other three in order,
// each in 10 bits over [-1/sqrt 2, 1/sqrt 2], with the sign chosen so that the dropped one is positive. q and -q are
// one rotation and pack alike. The per-component error is within about 1.5e-3 for a unit q.
[[nodiscard]] uint32_t packQuat(core::Quat q);

// The unit quaternion a code stands for (rebuilding the dropped component, then renormalising).
[[nodiscard]] core::Quat unpackQuat(uint32_t packed);

} // namespace kr::sim
