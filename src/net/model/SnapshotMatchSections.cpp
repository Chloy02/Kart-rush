// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The snapshot's events and match sections, one encoder and one decoder each, and the events' one wire-form check
// (wireFormEvent, B1). Split from SnapshotCodec.cpp and SnapshotSections.cpp for protocol 2 (M3, D15), which adds two
// event kinds and the match block; the layout of every section is written out at the top of SnapshotSections.cpp.
// Protocol 4 (M6 D17) widens the event kind, the wreck's cause and the pickup's weapon from u3 to u4.
#include "net/model/SnapshotCodec.hpp"
#include "sim/match/MatchState.hpp"
#include "sim/match/Weapons.hpp"

#include <cassert>
#include <limits>

namespace kr::net {

namespace {

using sim::DamageCause;
using sim::EntityId;
using sim::EventKind;
using sim::QuantizedWorld;
using sim::SimEvent;
using sim::Tick;

constexpr int kCodeBits = 4; // the event kind, a wreck's cause and a pickup's weapon (u3 before protocol 4)
constexpr size_t kEventHeaderBits = kCodeBits + 10;
constexpr size_t kEntityIdBits = 3 + 16 + 8;
constexpr size_t kSeatsCauseBits =
    3 + 4 + kCodeBits;              // KartWrecked: seatA, seatB, cause; LootPicked: seatA, box, weapon
constexpr uint32_t kWireNoSeat = 8; // KartWrecked's u4 seatB for kNoSeat; 9-15 name nothing
// Used by the encoders' asserts, which a release build does not compile.
[[maybe_unused]] constexpr uint32_t kMaxEventAge = 1023;
[[maybe_unused]] constexpr uint32_t kPairCooldownMax = 15;
[[maybe_unused]] constexpr uint32_t kMaxReadyOffset = 0xFFFF;
static_assert(kMaxEventsPerSnapshot <= 63, "the event count is a u6");
static_assert(kMaxEventAge == static_cast<uint32_t>(kMaxEventAgeTicks), "the outbox drops what the wire cannot age");
static_assert(sim::kMaxKarts == 8 && sim::kMaxLootBoxes == 16, "seats and spawns are u3, boxes u4");
static_assert(static_cast<int>(EventKind::LootPicked) < (1 << kCodeBits) &&
                  static_cast<int>(DamageCause::Shatter) < (1 << kCodeBits) && sim::kWeaponKinds <= (1 << kCodeBits),
              "the event kind, the cause and the weapon fit their u4");

[[nodiscard]] bool isSeat(uint8_t seat)
{
    return seat < sim::kMaxKarts;
}

[[nodiscard]] bool isCause(uint8_t v)
{
    return v >= static_cast<uint8_t>(DamageCause::Stinger) && v <= static_cast<uint8_t>(DamageCause::Shatter);
}

[[nodiscard]] bool isWeapon(uint8_t v)
{
    return v >= static_cast<uint8_t>(sim::WeaponKind::Stinger) && v < sim::kWeaponKinds;
}

void writeEntityId(detail::BitSink& s, uint32_t id)
{
    assert((id >> 24) < sim::kMaxKarts && "an entity's owner is a seat");
    s.bits(id >> 24, 3);
    s.bits((id >> 8) & 0xFFFFu, 16);
    s.bits(id & 0xFFu, 8);
}

[[nodiscard]] uint32_t readEntityId(BitReader& r)
{
    const auto owner = static_cast<uint8_t>(r.readBits(3));
    const uint32_t tickLow = r.readBits(16);
    const auto slot = static_cast<uint8_t>(r.readBits(8));
    return sim::makeEntityId(owner, tickLow, slot).value;
}

// The form a SimEvent has on the wire and after it, at this snapshot: its kind's fields, and an age the u10 holds.
[[maybe_unused]] [[nodiscard]] bool canonicalEvent(const SimEvent& e, Tick now)
{
    return e.tick <= now && now - e.tick <= kMaxEventAge && wireFormEvent(e);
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

// The match block in full. `now` is S: a waiting box goes as its ready tick's offset from S.
void writeBlock(detail::BitSink& s, const sim::MatchState& m, Tick now)
{
    for (const sim::SeatScore& seat : m.seats) {
        assert(isSeat(seat.respawnPoint) && seat.reserved == 0 && "a spawn is u3, and reserved is not on the wire");
        s.bits(seat.score, 8);
        s.bits(seat.deaths, 8);
        s.bits(seat.respawnPoint, 3);
    }
    for (const uint32_t ready : m.lootReadyTick) {
        s.flag(ready == 0);
        if (ready != 0) {
            assert(ready >= now && ready - now <= kMaxReadyOffset &&
                   "a waiting box is ready in S .. S+65535 (review minor 1)");
            s.bits(ready - now, 16);
        }
    }
}

[[nodiscard]] bool readBlock(BitReader& r, Tick now, sim::MatchState& m)
{
    for (sim::SeatScore& seat : m.seats) {
        const auto score = static_cast<uint8_t>(r.readBits(8));
        const auto deaths = static_cast<uint8_t>(r.readBits(8));
        seat = {score, deaths, static_cast<uint8_t>(r.readBits(3)), 0};
    }
    for (uint32_t& ready : m.lootReadyTick) {
        if (r.readBool()) {
            ready = 0;
            continue;
        }
        const uint64_t tick = uint64_t{now} + r.readBits(16);
        if (tick > std::numeric_limits<Tick>::max()) {
            return false; // past the largest tick: no sim wrote it
        }
        ready = static_cast<Tick>(tick);
    }
    return !r.failed();
}

} // namespace

bool wireFormEvent(const SimEvent& e)
{
    const bool ownedEntity = (e.entity >> 24) < sim::kMaxKarts;
    switch (e.kind) {
    case EventKind::KartBump:
        return e.reserved == 0 && isSeat(e.seatA) && isSeat(e.seatB) && e.entity == 0;
    case EventKind::EntitySpawned:
    case EventKind::EntityDespawned:
    case EventKind::EntityEvicted:
        return e.reserved == 0 && ownedEntity && e.seatA == sim::ownerOf(EntityId{e.entity}) && e.seatB == sim::kNoSeat;
    case EventKind::EntityHitKart:
        return e.reserved == 0 && isSeat(e.seatA) && ownedEntity && e.seatB == sim::kNoSeat;
    case EventKind::KartWrecked:
        return isSeat(e.seatA) && (isSeat(e.seatB) || e.seatB == sim::kNoSeat) && isCause(e.reserved) && e.entity == 0;
    case EventKind::LootPicked:
        return isSeat(e.seatA) && e.seatB == sim::kNoSeat && isWeapon(e.reserved) && e.entity < sim::kMaxLootBoxes;
    }
    return false;
}

namespace detail {

// ---- events ----

size_t eventBits(const SimEvent& e)
{
    switch (e.kind) {
    case EventKind::KartBump:
        return kEventHeaderBits + 3 + 3;
    case EventKind::EntitySpawned:
    case EventKind::EntityDespawned:
    case EventKind::EntityEvicted:
        return kEventHeaderBits + kEntityIdBits;
    case EventKind::EntityHitKart:
        return kEventHeaderBits + 3 + kEntityIdBits;
    case EventKind::KartWrecked:
    case EventKind::LootPicked:
        return kEventHeaderBits + kSeatsCauseBits;
    }
    return kEventHeaderBits; // not an event: the encoder asserts, and the decoder rejects the kind
}

void writeEvents(BitSink& s, std::span<const SimEvent> events, Tick now)
{
    assert(events.size() <= static_cast<size_t>(kMaxEventsPerSnapshot));
    s.bits(static_cast<uint32_t>(events.size()), 6);
    for (const SimEvent& e : events) {
        assert(canonicalEvent(e, now) && "an event travels as its kind, age and ids only");
        s.bits(static_cast<uint32_t>(e.kind), kCodeBits);
        s.bits(now - e.tick, 10);
        switch (e.kind) {
        case EventKind::KartBump:
            s.bits(e.seatA, 3);
            s.bits(e.seatB, 3);
            break;
        case EventKind::EntitySpawned:
        case EventKind::EntityDespawned:
        case EventKind::EntityEvicted:
            writeEntityId(s, e.entity);
            break;
        case EventKind::EntityHitKart:
            s.bits(e.seatA, 3);
            writeEntityId(s, e.entity);
            break;
        case EventKind::KartWrecked:
            s.bits(e.seatA, 3);
            s.bits(e.seatB == sim::kNoSeat ? kWireNoSeat : e.seatB, 4);
            s.bits(e.reserved, kCodeBits);
            break;
        case EventKind::LootPicked:
            s.bits(e.seatA, 3);
            s.bits(e.entity, 4);
            s.bits(e.reserved, kCodeBits);
            break;
        }
    }
}

bool readEvents(BitReader& r, Tick now, SnapshotContent& out)
{
    const uint32_t count = r.readBits(6);
    if (r.failed() || count > static_cast<uint32_t>(kMaxEventsPerSnapshot)) {
        return false;
    }
    out.eventCount = static_cast<int>(count);
    for (uint32_t i = 0; i < count; ++i) {
        SimEvent e;
        const uint32_t kind = r.readBits(kCodeBits);
        const uint32_t age = r.readBits(10);
        if (r.failed() || age > now) {
            return false;
        }
        e.tick = now - age;
        e.kind = static_cast<EventKind>(kind);
        switch (e.kind) {
        case EventKind::KartBump:
            e.seatA = static_cast<uint8_t>(r.readBits(3));
            e.seatB = static_cast<uint8_t>(r.readBits(3));
            break;
        case EventKind::EntitySpawned:
        case EventKind::EntityDespawned:
        case EventKind::EntityEvicted:
            // The wire says the entity and nothing else: the owner is the id's own, and there is no second seat.
            e.entity = readEntityId(r);
            e.seatA = sim::ownerOf(EntityId{e.entity});
            break;
        case EventKind::EntityHitKart:
            e.seatA = static_cast<uint8_t>(r.readBits(3));
            e.entity = readEntityId(r);
            break;
        case EventKind::KartWrecked: {
            e.seatA = static_cast<uint8_t>(r.readBits(3));
            const uint32_t seatB = r.readBits(4);
            e.seatB = seatB == kWireNoSeat ? sim::kNoSeat : static_cast<uint8_t>(seatB);
            e.reserved = static_cast<uint8_t>(r.readBits(kCodeBits));
            if (seatB > kWireNoSeat || !isCause(e.reserved)) {
                return false;
            }
            break;
        }
        case EventKind::LootPicked:
            e.seatA = static_cast<uint8_t>(r.readBits(3));
            e.entity = r.readBits(4);
            e.reserved = static_cast<uint8_t>(r.readBits(kCodeBits));
            if (!isWeapon(e.reserved)) {
                return false;
            }
            break;
        default:
            return false;
        }
        out.events[i] = e;
    }
    return !r.failed();
}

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
    const bool blockChanged = !delta || cur.match != baseline->match;
    if (delta) {
        s.flag(blockChanged);
    }
    if (blockChanged) {
        writeBlock(s, cur.match, cur.tick);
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
    if ((!delta || r.readBool()) && !readBlock(r, out.tick, out.match)) {
        return false;
    }
    return !r.failed();
}

} // namespace detail

} // namespace kr::net
