// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The snapshot's sections, one encoder and one decoder each (SnapshotCodec.cpp frames them into packets). Every
// section has a delta form against a baseline and a full form, and the full form is the delta's without its "changed"
// bits and with every group present.
//
//   inputs   u8 occupied. Per occupied seat, ascending: cmd applied at S · u1 repeated · u4 heldCount; when heldCount >
//   0,
//            u6 firstHeld-S-1 and cmdSeq(heldCount).
//   events   u6 count (at most 32). Per event, in the order given: u3 kind · u10 S-tick, then by kind: KartBump u3
//   seatA ·
//            u3 seatB; Entity{Spawned, Despawned, Evicted} eid; EntityHitKart u3 seatA · eid. eid is u3 owner · u16
//            spawn tick low bits · u8 slot, so an entity event carries nothing but its id.
//   match    RNG: in a delta u1 changed, then u64 state · u64 inc (an even inc is Malformed). Cooldowns: in a delta u1
//            changed, then 28 x u4 for the pairs i < j.
//   karts    Per seat 0-7: in a delta u1 changed (the kart differs from the baseline's), then u1 active. An active kart
//            has 8 groups, each preceded in a delta by u1 changed: position (posD, or pos in a full) · orientation u32
//            · velocity 3 x s16 · angular velocity 3 x s16 · suspension 4 x u12 · misc u8 flags, u1 life, u8 surface ·
//            timers, 10 x u16 (in a delta each with its own u1 changed) · combat u8 health, u8 weapon, u8 ammo, u4
//            lastAttacker (15 = none), and, when there is an attacker, u16 S-lastAttackTick.
//   entities Against the baseline's id-sorted list: u7 removed and that many u6 indices · u7 changed, each a u6 index
//            then 4 groups, each preceded by u1 changed: position posD · velocity velE · ticksLeft (u16, unless it is
//            the prediction) · misc u16 aux, u8 bounces, u8 flags · u7 new, then full entities. A full snapshot's
//            entities are the full ones, in the entity parts.
//   entity   u3 owner · u8 slot · u16 S-spawnTick · u3 kind · pos · velE · u16 ticksLeft · aux (u1 zero, else u16) · u8
//            bounces · u8 flags: at most 191 bits. The id is rebuilt from the owner, the spawn tick and the slot.
// pos is 3 x s21 at 1/1024 m; posD is, per axis, u1 small then an s12 delta (2 m either way) or an s21 absolute value;
// velE is u1 zero, else 3 x s16.
//
// A surviving entity's ticksLeft is predicted: the baseline's minus the ticks since it, down to 0. An entity that
// matches the prediction in every group is not in the changed list, so traps at rest cost nothing.
#include "net/model/SnapshotCodec.hpp"
#include "sim/world/EntityState.hpp"

#include <algorithm>
#include <cassert>
#include <limits>

namespace kr::net::detail {

namespace {

using sim::EntityId;
using sim::EventKind;
using sim::QuantizedEntity;
using sim::QuantizedKart;
using sim::QuantizedWorld;
using sim::SimEvent;
using sim::Tick;

using Position = std::array<int32_t, 3>;
using Velocity = std::array<int16_t, 3>;

constexpr int kPositionBits = 21;
constexpr int32_t kPositionMin = -(1 << (kPositionBits - 1)), kPositionMax = (1 << (kPositionBits - 1)) - 1;
constexpr int kDeltaBits = 12;
constexpr int32_t kDeltaMin = -(1 << (kDeltaBits - 1)), kDeltaMax = (1 << (kDeltaBits - 1)) - 1;
// Used by the encoders' asserts, which a release build does not compile.
[[maybe_unused]] constexpr uint32_t kMaxAge16 = 0xFFFF;
[[maybe_unused]] constexpr uint32_t kPairCooldownMax = 15;
constexpr uint32_t kNoAttacker = 15;
static_assert(sim::kMaxEntities <= 64, "entity indices are u6, counts are u7");

constexpr QuantizedKart kZeroKart{};
constexpr QuantizedEntity kZeroEntity{};

// The kart's 10 timers, in wire order.
constexpr std::array<uint16_t QuantizedKart::*, 10> kTimers{
    &QuantizedKart::boostTicks,    &QuantizedKart::stunTicks,    &QuantizedKart::freezeTicks,
    &QuantizedKart::invulnTicks,   &QuantizedKart::respawnTicks, &QuantizedKart::airTicks,
    &QuantizedKart::wallTicks,     &QuantizedKart::landingTicks, &QuantizedKart::charge,
    &QuantizedKart::weaponCooldown};

// A kind is known when the table has a row for it: kindDef gives None, and any value no kind has, the all-zero row,
// and no kind lives for 0 ticks. A new kind is therefore accepted as soon as it has a row.
[[nodiscard]] bool knownKind(uint8_t kind)
{
    return sim::kindDef(static_cast<sim::EntityKind>(kind)).lifetimeTicks != 0;
}

[[nodiscard]] uint32_t low32(uint64_t v)
{
    return static_cast<uint32_t>(v & 0xFFFFFFFFu);
}

[[nodiscard]] uint64_t readU64(BitReader& r)
{
    const uint64_t lo = r.readBits(32);
    const uint64_t hi = r.readBits(32);
    return lo | (hi << 32);
}

// ---- positions and velocities ----

void writePos(BitSink& s, const Position& p)
{
    for (const int32_t c : p) {
        assert(c >= kPositionMin && c <= kPositionMax && "a position beyond the wire's +-1024 m (kill height, m18)");
        s.sbits(c, kPositionBits);
    }
}

void readPos(BitReader& r, Position& p)
{
    for (int32_t& c : p) {
        c = r.readSigned(kPositionBits);
    }
}

void writePosDelta(BitSink& s, const Position& cur, const Position& base)
{
    for (size_t i = 0; i < cur.size(); ++i) {
        const int64_t d = int64_t{cur[i]} - int64_t{base[i]};
        const bool small = d >= kDeltaMin && d <= kDeltaMax;
        s.flag(small);
        if (small) {
            s.sbits(static_cast<int32_t>(d), kDeltaBits);
        } else {
            assert(cur[i] >= kPositionMin && cur[i] <= kPositionMax && "a position beyond the wire's +-1024 m");
            s.sbits(cur[i], kPositionBits);
        }
    }
}

// False when a delta carries a position outside the s21 range: a peer that is not ours, or a baseline gone wrong.
[[nodiscard]] bool readPosDelta(BitReader& r, const Position& base, Position& out)
{
    for (size_t i = 0; i < out.size(); ++i) {
        if (r.readBool()) {
            const int64_t v = int64_t{base[i]} + int64_t{r.readSigned(kDeltaBits)};
            if (v < kPositionMin || v > kPositionMax) {
                return false;
            }
            out[i] = static_cast<int32_t>(v);
        } else {
            out[i] = r.readSigned(kPositionBits);
        }
    }
    return !r.failed();
}

void writeVel16(BitSink& s, const Velocity& v)
{
    for (const int16_t c : v) {
        s.sbits(c, 16);
    }
}

void readVel16(BitReader& r, Velocity& v)
{
    for (int16_t& c : v) {
        c = static_cast<int16_t>(r.readSigned(16));
    }
}

[[nodiscard]] bool isZero(const Velocity& v)
{
    return v[0] == 0 && v[1] == 0 && v[2] == 0;
}

void writeVelE(BitSink& s, const Velocity& v)
{
    s.flag(isZero(v));
    if (!isZero(v)) {
        writeVel16(s, v);
    }
}

void readVelE(BitReader& r, Velocity& v)
{
    if (r.readBool()) {
        v = {};
    } else {
        readVel16(r, v);
    }
}

// ---- karts ----

[[nodiscard]] bool combatDiffers(const QuantizedKart& a, const QuantizedKart& b)
{
    return a.health != b.health || a.weapon != b.weapon || a.ammo != b.ammo || a.lastAttacker != b.lastAttacker ||
           a.lastAttackTick != b.lastAttackTick;
}

[[nodiscard]] bool timersDiffer(const QuantizedKart& a, const QuantizedKart& b)
{
    return std::any_of(kTimers.begin(), kTimers.end(), [&](auto t) { return a.*t != b.*t; });
}

// One active kart's groups. `base` is the baseline's kart (zero for a seat that was empty), or null for the full form.
void writeKart(BitSink& s, const QuantizedKart& k, const QuantizedKart* base, Tick now)
{
    const bool delta = base != nullptr;
    const QuantizedKart& b = delta ? *base : kZeroKart;
    // The group's "changed" bit in a delta, and whether its data follows: always in the full form.
    const auto lead = [&](bool differs) {
        if (delta) {
            s.flag(differs);
        }
        return !delta || differs;
    };
    if (lead(k.position != b.position)) {
        if (delta) {
            writePosDelta(s, k.position, b.position);
        } else {
            writePos(s, k.position);
        }
    }
    if (lead(k.orientation != b.orientation)) {
        s.bits(k.orientation, 32);
    }
    if (lead(k.velocity != b.velocity)) {
        writeVel16(s, k.velocity);
    }
    if (lead(k.angularVelocity != b.angularVelocity)) {
        writeVel16(s, k.angularVelocity);
    }
    if (lead(k.suspension != b.suspension)) {
        for (const uint16_t v : k.suspension) {
            assert(v < 4096 && "a suspension code beyond the wire's u12");
            s.bits(v, 12);
        }
    }
    if (lead(k.flags != b.flags || k.life != b.life || k.surface != b.surface)) {
        assert(k.life <= 1);
        s.bits(k.flags, 8);
        s.bits(k.life, 1);
        s.bits(k.surface, 8);
    }
    if (lead(timersDiffer(k, b))) {
        for (const auto t : kTimers) {
            if (delta) {
                s.flag(k.*t != b.*t);
                if (k.*t != b.*t) {
                    s.bits(k.*t, 16);
                }
            } else {
                s.bits(k.*t, 16);
            }
        }
    }
    if (lead(combatDiffers(k, b))) {
        s.bits(k.health, 8);
        s.bits(k.weapon, 8);
        s.bits(k.ammo, 8);
        assert(k.lastAttacker >= -1 && k.lastAttacker <= 7);
        if (k.lastAttacker < 0) {
            assert(k.lastAttackTick == 0 && "no attacker: M3 clears the tick with it");
            s.bits(kNoAttacker, 4);
        } else {
            assert(k.lastAttackTick <= now && now - k.lastAttackTick <= kMaxAge16);
            s.bits(static_cast<uint32_t>(k.lastAttacker), 4);
            s.bits(now - k.lastAttackTick, 16);
        }
    }
}

// k starts as the baseline's kart (or zero) and takes each group the stream carries.
[[nodiscard]] bool readKart(BitReader& r, bool delta, Tick now, QuantizedKart& k)
{
    const auto present = [&] { return !delta || r.readBool(); };
    if (present()) {
        if (delta) {
            const Position base = k.position;
            if (!readPosDelta(r, base, k.position)) {
                return false;
            }
        } else {
            readPos(r, k.position);
        }
    }
    if (present()) {
        k.orientation = r.readBits(32);
    }
    if (present()) {
        readVel16(r, k.velocity);
    }
    if (present()) {
        readVel16(r, k.angularVelocity);
    }
    if (present()) {
        for (uint16_t& v : k.suspension) {
            v = static_cast<uint16_t>(r.readBits(12));
        }
    }
    if (present()) {
        k.flags = static_cast<uint8_t>(r.readBits(8));
        k.life = static_cast<uint8_t>(r.readBits(1));
        k.surface = static_cast<uint8_t>(r.readBits(8));
    }
    if (present()) {
        for (const auto t : kTimers) {
            if (!delta || r.readBool()) {
                k.*t = static_cast<uint16_t>(r.readBits(16));
            }
        }
    }
    if (present()) {
        k.health = static_cast<uint8_t>(r.readBits(8));
        k.weapon = static_cast<uint8_t>(r.readBits(8));
        k.ammo = static_cast<uint8_t>(r.readBits(8));
        const uint32_t attacker = r.readBits(4);
        if (attacker == kNoAttacker) {
            k.lastAttacker = -1;
            k.lastAttackTick = 0;
        } else if (attacker < sim::kMaxKarts) {
            k.lastAttacker = static_cast<int8_t>(attacker);
            const uint32_t age = r.readBits(16);
            if (age > now) {
                return false;
            }
            k.lastAttackTick = now - age;
        } else {
            return false; // 8..14 name no seat
        }
    }
    return !r.failed();
}

// ---- entities ----

[[nodiscard]] uint16_t predictedTicksLeft(uint16_t baseline, uint32_t elapsed)
{
    return elapsed >= baseline ? uint16_t{0} : static_cast<uint16_t>(baseline - elapsed);
}

// What an entity's id cannot say about it: a different kind, owner or spawn tick under one id is a different entity.
[[nodiscard]] bool sameIdentity(const QuantizedEntity& a, const QuantizedEntity& b)
{
    return a.kind == b.kind && a.ownerSeat == b.ownerSeat && a.spawnTick == b.spawnTick;
}

[[nodiscard]] bool miscDiffers(const QuantizedEntity& a, const QuantizedEntity& b)
{
    return a.aux != b.aux || a.bounces != b.bounces || a.flags != b.flags;
}

// An entity that is the prediction in every group has no entry in the changed list.
[[nodiscard]] bool entityChanged(const QuantizedEntity& base, const QuantizedEntity& cur, uint32_t elapsed)
{
    return cur.position != base.position || cur.velocity != base.velocity ||
           cur.ticksLeft != predictedTicksLeft(base.ticksLeft, elapsed) || miscDiffers(cur, base);
}

void writeEntityChange(BitSink& s, const QuantizedEntity& base, const QuantizedEntity& cur, uint32_t elapsed)
{
    const bool pos = cur.position != base.position;
    s.flag(pos);
    if (pos) {
        writePosDelta(s, cur.position, base.position);
    }
    const bool vel = cur.velocity != base.velocity;
    s.flag(vel);
    if (vel) {
        writeVelE(s, cur.velocity);
    }
    const bool ticks = cur.ticksLeft != predictedTicksLeft(base.ticksLeft, elapsed);
    s.flag(ticks);
    if (ticks) {
        s.bits(cur.ticksLeft, 16);
    }
    const bool misc = miscDiffers(cur, base);
    s.flag(misc);
    if (misc) {
        s.bits(cur.aux, 16);
        s.bits(cur.bounces, 8);
        s.bits(cur.flags, 8);
    }
}

[[nodiscard]] bool readEntityChange(BitReader& r, const QuantizedEntity& base, QuantizedEntity& e)
{
    if (r.readBool() && !readPosDelta(r, base.position, e.position)) {
        return false;
    }
    if (r.readBool()) {
        readVelE(r, e.velocity);
    }
    if (r.readBool()) {
        e.ticksLeft = static_cast<uint16_t>(r.readBits(16));
    }
    if (r.readBool()) {
        e.aux = static_cast<uint16_t>(r.readBits(16));
        e.bounces = static_cast<uint8_t>(r.readBits(8));
        e.flags = static_cast<uint8_t>(r.readBits(8));
    }
    return !r.failed();
}

} // namespace

// ---- match state ----

void writeMatchState(BitSink& s, const QuantizedWorld& cur, const QuantizedWorld* baseline)
{
    const bool delta = baseline != nullptr;
    const bool rngChanged = !delta || cur.rngState != baseline->rngState || cur.rngInc != baseline->rngInc;
    if (delta) {
        s.flag(rngChanged);
    }
    if (rngChanged) {
        s.bits(low32(cur.rngState), 32);
        s.bits(static_cast<uint32_t>(cur.rngState >> 32), 32);
        s.bits(low32(cur.rngInc), 32);
        s.bits(static_cast<uint32_t>(cur.rngInc >> 32), 32);
    }
    const bool cooldownsChanged = !delta || cur.pairCooldown != baseline->pairCooldown;
    if (delta) {
        s.flag(cooldownsChanged);
    }
    if (cooldownsChanged) {
        for (const uint8_t c : cur.pairCooldown) {
            assert(c <= kPairCooldownMax && "a pair cooldown beyond the wire's u4");
            s.bits(c, 4);
        }
    }
}

bool readMatchState(BitReader& r, const QuantizedWorld* baseline, QuantizedWorld& out)
{
    const bool delta = baseline != nullptr;
    if (!delta || r.readBool()) {
        const uint64_t state = readU64(r);
        const uint64_t inc = readU64(r);
        if ((inc & 1u) == 0) {
            return false; // PCG needs an odd increment: refused here, before anything calls Rng::fromRaw (C3)
        }
        out.rngState = state;
        out.rngInc = inc;
    }
    if (!delta || r.readBool()) {
        for (uint8_t& c : out.pairCooldown) {
            c = static_cast<uint8_t>(r.readBits(4));
        }
    }
    return !r.failed();
}

// ---- karts ----

void writeKarts(BitSink& s, const QuantizedWorld& cur, const QuantizedWorld* baseline, Tick now)
{
    for (size_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        const QuantizedKart& k = cur.karts[seat];
        assert(k.active <= 1 && (k.active == 1 || k == kZeroKart) && "an empty seat is all-zero");
        // A baseline kart that is empty is the zero kart, whatever bytes its slot holds.
        const QuantizedKart* base = nullptr;
        if (baseline != nullptr) {
            base = baseline->karts[seat].active != 0 ? &baseline->karts[seat] : &kZeroKart;
            const bool changed = k != *base;
            s.flag(changed);
            if (!changed) {
                continue;
            }
        }
        s.flag(k.active != 0);
        if (k.active != 0) {
            writeKart(s, k, base, now);
        }
    }
}

bool readKarts(BitReader& r, const QuantizedWorld* baseline, Tick now, QuantizedWorld& out)
{
    for (size_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        const QuantizedKart* base = nullptr;
        QuantizedKart& k = out.karts[seat];
        if (baseline != nullptr) {
            base = baseline->karts[seat].active != 0 ? &baseline->karts[seat] : &kZeroKart;
            if (!r.readBool()) {
                k = *base;
                continue;
            }
        }
        if (!r.readBool()) {
            k = kZeroKart;
            continue;
        }
        k = base != nullptr ? *base : kZeroKart;
        k.active = 1;
        if (!readKart(r, base != nullptr, now, k)) {
            return false;
        }
    }
    return !r.failed();
}

// ---- entities ----

size_t fullEntityBits(const QuantizedEntity& e)
{
    const size_t velocity = isZero(e.velocity) ? 1 : 49;
    const size_t aux = e.aux == 0 ? 1 : 17;
    return 3 + 8 + 16 + 3 + 63 + velocity + 16 + aux + 8 + 8;
}

void writeFullEntity(BitSink& s, const QuantizedEntity& e, Tick now)
{
    assert(e.ownerSeat < sim::kMaxKarts && sim::ownerOf(EntityId{e.id}) == e.ownerSeat &&
           e.id == sim::makeEntityId(e.ownerSeat, e.spawnTick, sim::slotOf(EntityId{e.id})).value &&
           "an entity's id is made of its owner, spawn tick and slot");
    assert(e.spawnTick <= now && now - e.spawnTick <= kMaxAge16 && "an entity's age is a u16");
    s.bits(e.ownerSeat, 3);
    s.bits(sim::slotOf(EntityId{e.id}), 8);
    s.bits(now - e.spawnTick, 16);
    s.bits(e.kind, 3);
    writePos(s, e.position);
    writeVelE(s, e.velocity);
    s.bits(e.ticksLeft, 16);
    s.flag(e.aux == 0);
    if (e.aux != 0) {
        s.bits(e.aux, 16);
    }
    s.bits(e.bounces, 8);
    s.bits(e.flags, 8);
}

bool readFullEntity(BitReader& r, Tick now, QuantizedEntity& out)
{
    const auto owner = static_cast<uint8_t>(r.readBits(3));
    const auto slot = static_cast<uint8_t>(r.readBits(8));
    const uint32_t age = r.readBits(16);
    const auto kind = static_cast<uint8_t>(r.readBits(3));
    if (r.failed() || age > now || !knownKind(kind)) {
        return false;
    }
    out = QuantizedEntity{};
    out.ownerSeat = owner;
    out.spawnTick = now - age;
    out.id = sim::makeEntityId(owner, out.spawnTick, slot).value;
    out.kind = kind;
    readPos(r, out.position);
    readVelE(r, out.velocity);
    out.ticksLeft = static_cast<uint16_t>(r.readBits(16));
    out.aux = r.readBool() ? uint16_t{0} : static_cast<uint16_t>(r.readBits(16));
    out.bounces = static_cast<uint8_t>(r.readBits(8));
    out.flags = static_cast<uint8_t>(r.readBits(8));
    return !r.failed();
}

void writeEntitiesDelta(BitSink& s, const QuantizedWorld& cur, const QuantizedWorld& baseline, Tick now)
{
    assert(cur.entityCount <= sim::kMaxEntities && baseline.entityCount <= sim::kMaxEntities);
    const size_t nc = std::min<size_t>(cur.entityCount, sim::kMaxEntities);
    const size_t nb = std::min<size_t>(baseline.entityCount, sim::kMaxEntities);
    const uint32_t elapsed = now - baseline.tick;

    // One walk over both id-sorted lists. An entity under the same id with another identity is removed and added.
    std::array<uint8_t, sim::kMaxEntities> removed{}, added{};
    std::array<std::array<uint8_t, 2>, sim::kMaxEntities> changed{}; // baseline index, current index
    size_t removedCount = 0, addedCount = 0, changedCount = 0;
    size_t i = 0, j = 0;
    while (i < nb || j < nc) {
        if (j == nc || (i < nb && baseline.entities[i].id < cur.entities[j].id)) {
            removed[removedCount++] = static_cast<uint8_t>(i++);
        } else if (i == nb || cur.entities[j].id < baseline.entities[i].id) {
            added[addedCount++] = static_cast<uint8_t>(j++);
        } else {
            const QuantizedEntity& b = baseline.entities[i];
            const QuantizedEntity& c = cur.entities[j];
            if (!sameIdentity(b, c)) {
                removed[removedCount++] = static_cast<uint8_t>(i);
                added[addedCount++] = static_cast<uint8_t>(j);
            } else if (entityChanged(b, c, elapsed)) {
                changed[changedCount++] = {static_cast<uint8_t>(i), static_cast<uint8_t>(j)};
            }
            ++i;
            ++j;
        }
    }

    s.bits(static_cast<uint32_t>(removedCount), 7);
    for (size_t k = 0; k < removedCount; ++k) {
        s.bits(removed[k], 6);
    }
    s.bits(static_cast<uint32_t>(changedCount), 7);
    for (size_t k = 0; k < changedCount; ++k) {
        s.bits(changed[k][0], 6);
        writeEntityChange(s, baseline.entities[changed[k][0]], cur.entities[changed[k][1]], elapsed);
    }
    s.bits(static_cast<uint32_t>(addedCount), 7);
    for (size_t k = 0; k < addedCount; ++k) {
        writeFullEntity(s, cur.entities[added[k]], now);
    }
}

bool readEntitiesDelta(BitReader& r, Tick now, const QuantizedWorld& baseline, QuantizedWorld& out)
{
    const size_t nb = std::min<size_t>(baseline.entityCount, sim::kMaxEntities);
    const uint32_t elapsed = now - baseline.tick;

    const uint32_t removedCount = r.readBits(7);
    if (r.failed() || removedCount > nb) {
        return false;
    }
    std::array<bool, sim::kMaxEntities> removed{};
    int previous = -1;
    for (uint32_t k = 0; k < removedCount; ++k) {
        const uint32_t index = r.readBits(6);
        if (r.failed() || index >= nb || static_cast<int>(index) <= previous) {
            return false; // out of the list, or not in the ascending order the encoder writes
        }
        removed[index] = true;
        previous = static_cast<int>(index);
    }

    // The survivors, each with its predicted ticksLeft; the changed list then overrides what it carries.
    std::array<QuantizedEntity, sim::kMaxEntities> kept{};
    std::array<size_t, sim::kMaxEntities> keptAt{};
    size_t keptCount = 0;
    for (size_t i = 0; i < nb; ++i) {
        if (!removed[i]) {
            kept[keptCount] = baseline.entities[i];
            kept[keptCount].ticksLeft = predictedTicksLeft(baseline.entities[i].ticksLeft, elapsed);
            keptAt[i] = keptCount++;
        }
    }

    const uint32_t changedCount = r.readBits(7);
    if (r.failed() || changedCount > keptCount) {
        return false;
    }
    previous = -1;
    for (uint32_t k = 0; k < changedCount; ++k) {
        const uint32_t index = r.readBits(6);
        if (r.failed() || index >= nb || static_cast<int>(index) <= previous || removed[index]) {
            return false;
        }
        previous = static_cast<int>(index);
        if (!readEntityChange(r, baseline.entities[index], kept[keptAt[index]])) {
            return false;
        }
    }

    const uint32_t addedCount = r.readBits(7);
    if (r.failed() || keptCount + addedCount > static_cast<size_t>(sim::kMaxEntities)) {
        return false;
    }
    std::array<QuantizedEntity, sim::kMaxEntities> added{};
    for (uint32_t k = 0; k < addedCount; ++k) {
        if (!readFullEntity(r, now, added[k])) {
            return false;
        }
    }

    // Merge the two id-sorted lists, refusing any output that does not strictly ascend: that catches a duplicate id and
    // an added list that is not in order.
    out.entities = {};
    size_t count = 0, a = 0, b = 0;
    while (a < keptCount || b < addedCount) {
        const bool takeKept = b == addedCount || (a < keptCount && kept[a].id < added[b].id);
        const QuantizedEntity& e = takeKept ? kept[a++] : added[b++];
        if (count > 0 && e.id <= out.entities[count - 1].id) {
            return false;
        }
        out.entities[count++] = e;
    }
    out.entityCount = static_cast<uint32_t>(count);
    return true;
}

bool validWorld(const QuantizedWorld& w)
{
    if (w.entityCount > sim::kMaxEntities || (w.rngInc & 1u) == 0) {
        return false;
    }
    for (const QuantizedKart& k : w.karts) {
        if (k.active == 0) {
            if (k != kZeroKart) {
                return false;
            }
        } else if (k.active != 1 || k.life > 1 || k.lastAttacker < -1 || k.lastAttacker >= sim::kMaxKarts) {
            return false;
        }
    }
    for (size_t i = 0; i < w.entities.size(); ++i) {
        const QuantizedEntity& e = w.entities[i];
        if (i >= w.entityCount) {
            if (e != kZeroEntity) {
                return false;
            }
        } else if (!knownKind(e.kind) || e.ownerSeat >= sim::kMaxKarts || sim::ownerOf(EntityId{e.id}) != e.ownerSeat ||
                   (i > 0 && e.id <= w.entities[i - 1].id)) {
            return false;
        }
    }
    return true;
}

} // namespace kr::net::detail
