// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Driving the snapshot codec in the tests (Task 14): encode and decode helpers that count bits independently of the
// output bytes, the hand-built raw packets that write what the encoder never would, and the large compositions the
// packet limit is gated on (the fire-spam steady state, the entity cap). Shared by SnapshotLayoutTest.cpp,
// SnapshotLimitTest.cpp and SnapshotDecoderTest.cpp; no TEST_CASE lives here, and every function is inline.
#pragma once

#include "net/model/BitPacking.hpp"
#include "net/model/SnapshotCodec.hpp"
#include "net/model/Wire.hpp"
#include "sim/Events.hpp"
#include "sim/Quantization.hpp"
#include "sim/SimTypes.hpp"
#include "sim/match/MatchState.hpp"
#include "support/SnapshotTestWorlds.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <span>
#include <vector>

namespace kr::test::snapshot {

// ---- driving the codec ----

inline std::span<const uint8_t> part(const SnapshotParts& p, int i)
{
    return std::span<const uint8_t>(p.bytes[static_cast<size_t>(i)]).first(p.sizes[static_cast<size_t>(i)]);
}

// Gives the decoder `c` as its newest complete snapshot, through full parts.
inline void prime(SnapshotDecoder& d, const SnapshotContent& c)
{
    SnapshotParts parts;
    REQUIRE(encodeFullSnapshot(c, parts));
    SnapshotContent out;
    DecodeStatus last{};
    for (int i = 0; i < parts.count; ++i) {
        last = d.decode(part(parts, i), out);
    }
    REQUIRE(last == DecodeStatus::Complete);
}

struct Delta {
    DeltaEncodeResult result;
    std::array<uint8_t, kMaxPacketPayload> bytes{};
    [[nodiscard]] std::span<const uint8_t> packet() const { return std::span<const uint8_t>(bytes).first(result.size); }
};

inline Delta encodeDelta(const SnapshotContent& c, const QuantizedWorld& baseline)
{
    Delta d;
    d.result = encodeDeltaSnapshot(c, baseline, d.bytes);
    return d;
}

// The exact bits of the delta with its first `events` events, counted from the sections, independently of the bytes.
inline size_t deltaBits(const SnapshotContent& c, const QuantizedWorld& base, int events)
{
    detail::BitSink s;
    s.bits(0, 8 + 32 + 7 + 8 + 8 + 16); // type, S, S - baseline, lead, newest held input, echoMs
    detail::writeInputs(s, c.inputs, c.header.tick);
    detail::writeEvents(s, std::span<const SimEvent>(c.events).first(static_cast<size_t>(events)), c.header.tick);
    detail::writeMatchState(s, c.state, &base);
    detail::writeKarts(s, c.state, &base, c.header.tick);
    detail::writeEntitiesDelta(s, c.state, base, c.header.tick);
    return s.bitCount();
}

// A delta round trip through a decoder that holds only the baseline.
inline DecodeStatus roundTrip(const SnapshotContent& c, const QuantizedWorld& base, SnapshotContent& out)
{
    SnapshotDecoder d;
    prime(d, contentOf(base));
    const Delta enc = encodeDelta(c, base);
    REQUIRE(enc.result.fits);
    return d.decode(enc.packet(), out);
}

// ---- hand-built packets ----

struct Bits {
    std::array<uint8_t, 4096> buf{};
    BitWriter w{buf};
    size_t n = 0;
    Bits& u(uint32_t v, int bits)
    {
        w.writeBits(v, bits);
        n += static_cast<size_t>(bits);
        return *this;
    }
    Bits& s(int32_t v, int bits)
    {
        w.writeSigned(v, bits);
        n += static_cast<size_t>(bits);
        return *this;
    }
    Bits& u64(uint64_t v) { return u(static_cast<uint32_t>(v), 32).u(static_cast<uint32_t>(v >> 32), 32); }
    [[nodiscard]] std::vector<uint8_t> bytes() const
    {
        return {buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>((n + 7) / 8)};
    }
};

// An entity's fields as written, so that a test can write one the encoder never would.
struct RawEntity {
    uint32_t owner = 1, slot = 0, age = 5, kind = 1;
    std::array<int32_t, 3> pos{};
};

inline Bits& rawEntity(Bits& b, const RawEntity& e)
{
    b.u(e.owner, 3).u(e.slot, 8).u(e.age, 16).u(e.kind, 4); // protocol 4: the kind is a u4
    for (const int32_t c : e.pos) {
        b.s(c, 21);
    }
    return b.u(1, 1).u(10, 16).u(1, 1).u(0, 8).u(0, 8); // velocity zero, ticksLeft 10, aux zero, bounces, flags
}

inline Bits& partHeader(Bits& b, Tick s, uint32_t part, uint32_t partCount)
{
    return b.u(6, 8).u(s, 32).u(part, 2).u(partCount, 2);
}

// The match block of protocol 2 (M3) all-zero, in full: per seat u8 score, u8 deaths, u3 respawnPoint; per box u1 zero.
inline Bits& zeroMatchBlock(Bits& b)
{
    for (int seat = 0; seat < kMaxKarts; ++seat) {
        b.u(0, 8).u(0, 8).u(0, 3);
    }
    for (int box = 0; box < kMaxLootBoxes; ++box) {
        b.u(1, 1);
    }
    return b;
}

// A part 0 with nobody in it: no inputs, no events, no active kart. `kart0` is called to write seat 0, active, in full.
template <typename Kart0>
inline void rawPartZero(Bits& b, Tick s, uint32_t partCount, uint64_t inc, uint32_t events, Kart0 kart0)
{
    partHeader(b, s, 0, partCount).s(kLeadUnknown, 8).s(-128, 8).u(0, 16);
    b.u(0, 8).u(events, 6);
    b.u64(1).u64(inc);
    for (int i = 0; i < kPairCooldownCount; ++i) {
        b.u(0, 4);
    }
    zeroMatchBlock(b);
    kart0(b);
    for (int seat = 1; seat < kMaxKarts; ++seat) {
        b.u(0, 1);
    }
}

inline void inactiveKart0(Bits& b)
{
    b.u(0, 1);
}

// Seat 0 active, in full, with the given lastAttacker code (15 = none) in its combat group, and its age.
inline void activeKart0(Bits& b, uint32_t attackerCode, uint32_t age = 3)
{
    b.u(1, 1);
    for (int i = 0; i < 3; ++i) {
        b.s(i, 21);
    }
    b.u(0, 32);
    for (int i = 0; i < 6; ++i) {
        b.s(0, 16);
    }
    for (int i = 0; i < 4; ++i) {
        b.u(0, 12);
    }
    b.u(0, 8).u(0, 1).u(0, 8);
    for (int i = 0; i < 10; ++i) {
        b.u(0, 16);
    }
    b.u(100, 8).u(0, 8).u(0, 8).u(attackerCode, 4);
    if (attackerCode != 15) {
        b.u(age, 16); // also after a code that names no seat, so that a decoder that took it would find a whole kart
    }
}

inline Bits& rawEntityPart(Bits& b, Tick s, uint32_t part, uint32_t partCount, uint32_t total, uint32_t first,
                           const std::vector<RawEntity>& entities)
{
    partHeader(b, s, part, partCount).u(total, 7).u(first, 7).u(static_cast<uint32_t>(entities.size()), 7);
    for (const RawEntity& e : entities) {
        rawEntity(b, e);
    }
    return b;
}

// A delta's header (S - baseline = age, lead unknown, no ack) and the sections as the callables write them; match state
// (RNG, cooldowns and the match block) and karts are unchanged. The baseline is whatever the decoder holds at S - age.
template <typename Inputs, typename Events, typename Entities>
void rawDelta(Bits& b, Tick s, uint32_t age, Inputs inputs, Events events, Entities entities)
{
    b.u(5, 8).u(s, 32).u(age, 7).s(kLeadUnknown, 8).s(-128, 8).u(0, 16);
    inputs(b);
    events(b);
    b.u(0, 1).u(0, 1).u(0, 1);
    for (int seat = 0; seat < kMaxKarts; ++seat) {
        b.u(0, 1);
    }
    entities(b);
}

inline void noInputs(Bits& b)
{
    b.u(0, 8);
}

inline void noEvents(Bits& b)
{
    b.u(0, 6);
}

inline void noEntities(Bits& b)
{
    b.u(0, 7).u(0, 7).u(0, 7);
}

// Seat 0 occupied, holding `n` inputs (n up to 15, though the format allows 12): the first command in full, the rest
// "same".
inline auto heldRun(uint32_t n)
{
    return [n](Bits& b) {
        b.u(0x01, 8).s(0, 8).s(0, 8).u(0, 3).u(0, 1).u(n, 4);
        if (n > 0) {
            b.u(0, 6).s(0, 8).s(0, 8).u(0, 3);
            for (uint32_t i = 1; i < n; ++i) {
                b.u(1, 1);
            }
        }
    };
}

// `n` KartBump events, each 20 bits (protocol 4's u4 kind), written under a count of `count` (which a test may set
// above what it writes).
inline auto bumps(uint32_t n, uint32_t count)
{
    return [n, count](Bits& b) {
        b.u(count, 6);
        for (uint32_t i = 0; i < n; ++i) {
            b.u(1, 4).u(0, 10).u(1, 3).u(2, 3);
        }
    };
}

// `n` entities whose ids ascend (owner, then slot, all spawned at the same tick), each valid; up to 127 of them.
inline std::vector<RawEntity> ascending(uint32_t n)
{
    std::vector<RawEntity> list;
    for (uint32_t i = 0; i < n; ++i) {
        list.push_back(RawEntity{i / 32, i % 32, 5, 1, {}});
    }
    return list;
}

// A delta's entity section that removes `removed` baseline entities (indices 0, 1, ...), changes `changed` (indices 0,
// 1,
// ..., with nothing changed in them) and adds the given entities.
inline auto entityDelta(uint32_t removed, uint32_t changed, const std::vector<RawEntity>& added)
{
    return [=](Bits& b) {
        b.u(removed, 7);
        for (uint32_t i = 0; i < removed; ++i) {
            b.u(i % 64, 6);
        }
        b.u(changed, 7);
        for (uint32_t i = 0; i < changed; ++i) {
            b.u(i % 64, 6).u(0, 1).u(0, 1).u(0, 1).u(0, 1);
        }
        b.u(static_cast<uint32_t>(added.size()), 7);
        for (const RawEntity& e : added) {
            rawEntity(b, e);
        }
    };
}

inline DecodeStatus decodeBytes(SnapshotDecoder& d, const std::vector<uint8_t>& bytes)
{
    SnapshotContent out;
    return d.decode(bytes, out);
}

// Part 0 then part 1 into a fresh decoder: what the decoder says once it has taken both, or of part 0 if that is bad.
inline DecodeStatus decodeTwoParts(const Bits& p0, const Bits& p1)
{
    SnapshotDecoder d;
    const DecodeStatus first = decodeBytes(d, p0.bytes());
    return first != DecodeStatus::NeedOtherPart ? first : decodeBytes(d, p1.bytes());
}

// The reviewer's fire-spam composition (firespam.py): 32 live rockets that are all new against a baseline 12 ticks old,
// and the 32 of the baseline gone; 8 karts at absolute positions changed in every group but combat, and 2 of the
// timers; `held` held inputs per seat after the applied one; RNG unchanged, cooldowns changed; `events` events.
struct FireSpam {
    QuantizedWorld base, cur;
    SnapshotContent content;
};

inline FireSpam fireSpam(const std::array<int, kMaxKarts>& held, int events)
{
    FireSpam f;
    const Tick s = 30012;
    f.base = worldAt(s - 12);
    f.cur = f.base;
    f.cur.tick = s;
    for (uint8_t& c : f.cur.pairCooldown) {
        c = 7;
    }
    std::vector<QuantizedEntity> was, now;
    for (uint8_t i = 0; i < 32; ++i) {
        was.push_back(mover(EntityKind::TestRocket, i % 8, 29000 + i, i, 10 * i));
        now.push_back(
            mover(EntityKind::TestRocket, i % 8, s - 6 + i / 8, static_cast<uint8_t>(i / 8 * 4 + i % 4), 20 * i));
    }
    setEntities(f.base, was);
    setEntities(f.cur, now);
    for (size_t i = 0; i < kMaxKarts; ++i) {
        f.base.karts[i] = kartAt(static_cast<int32_t>(i) * 1000, 40, 0);
        f.cur.karts[i] = changedKart(f.base.karts[i]);
        f.cur.karts[i].charge = f.base.karts[i].charge; // 2 timers move: boost and stun
        f.cur.karts[i].health = f.base.karts[i].health, f.cur.karts[i].weapon = f.base.karts[i].weapon;
        f.cur.karts[i].ammo = f.base.karts[i].ammo; // combat unchanged
    }
    f.content = contentOf(f.cur);
    fillInputs(f.content, held);
    std::vector<SimEvent> list;
    for (int i = 0; i < events; ++i) {
        const EventKind kind = i % 3 == 0 ? EventKind::EntitySpawned
                                          : (i % 3 == 1 ? EventKind::EntityEvicted : EventKind::EntityDespawned);
        list.push_back(entityEvent(kind, s - i % 5, f.cur.entities[static_cast<size_t>(i)].id));
    }
    setEvents(f.content, list);
    return f;
}

// At most `limit` events that take exactly `bits` bits between them (20, 41 or 44 each since protocol 4: a bump, an
// entity event, a hit), found by dynamic programming; none when there is no such list, and when bits is 0.
inline std::vector<SimEvent> eventsOfBits(size_t bits, Tick now, uint32_t entity, size_t limit)
{
    constexpr std::array<size_t, 3> cost{20, 41, 44};
    std::vector<int> fewest(bits + 1, 1000), last(bits + 1, -1);
    fewest[0] = 0;
    for (size_t b = 1; b <= bits; ++b) {
        for (size_t k = 0; k < cost.size(); ++k) {
            if (b >= cost[k] && fewest[b - cost[k]] + 1 < fewest[b]) {
                fewest[b] = fewest[b - cost[k]] + 1;
                last[b] = static_cast<int>(k);
            }
        }
    }
    std::vector<SimEvent> list;
    if (bits == 0 || fewest[bits] > static_cast<int>(limit)) {
        return list;
    }
    for (size_t b = bits; b > 0; b -= cost[static_cast<size_t>(last[b])]) {
        const int k = last[b];
        list.push_back(k == 0
                           ? bumpEvent(now - 1, 1, 2)
                           : entityEvent(k == 1 ? EventKind::EntityEvicted : EventKind::EntityHitKart, now, entity, 3));
    }
    return list;
}

// The hard checks of Major 2, independent of the exact sizes: the delta fits one packet and decodes to its source, the
// written events are a prefix of the due ones, and the prefix ends exactly where one more event would pass the limit.
inline void checkPacketLimit(const FireSpam& f, const Delta& d)
{
    REQUIRE(d.result.fits);
    CHECK(d.result.size <= kMaxPacketPayload);
    const int n = d.result.eventsWritten;
    CHECK(d.result.size == (deltaBits(f.content, f.base, n) + 7) / 8);
    CHECK((n == f.content.eventCount || deltaBits(f.content, f.base, n + 1) > kLimitBits));
    SnapshotDecoder dec;
    prime(dec, contentOf(f.base));
    SnapshotContent back;
    REQUIRE(dec.decode(d.packet(), back) == DecodeStatus::Complete);
    CHECK(back.state == f.cur);
    REQUIRE(back.eventCount == n);
    CHECK(std::equal(back.events.begin(), back.events.begin() + n, f.content.events.begin()));
}

// 8 karts, `moving` projectiles with a velocity, the rest of the 64 traps, 32 events due, 8 x 12 held inputs.
inline SnapshotContent atTheCap(bool dearEntities, Tick s = 40000)
{
    QuantizedWorld w = worldAt(s);
    for (size_t i = 0; i < kMaxKarts; ++i) {
        w.karts[i] = changedKart(kartAt(static_cast<int32_t>(i) * 1000, 0, 0));
    }
    std::vector<QuantizedEntity> list;
    for (uint8_t i = 0; i < 32; ++i) {
        list.push_back(mover(i % 2 == 0 ? EntityKind::TestRocket : EntityKind::TestBouncer, i % 8, s - 50, i, 100 * i));
    }
    for (uint8_t i = 0; i < 24; ++i) {
        QuantizedEntity m = makeEntity(EntityKind::TestMine, i % 8, s - 900, static_cast<uint8_t>(40 + i));
        m.position = {i * 100, 0, 0};
        list.push_back(m);
    }
    for (uint8_t i = 0; i < 8; ++i) {
        QuantizedEntity t = makeEntity(EntityKind::TestTurret, i, s - 300, 90);
        t.position = {0, i * 100, 0};
        list.push_back(t);
    }
    if (dearEntities) { // every entity at the format's most: a velocity and an aux
        for (QuantizedEntity& e : list) {
            e.velocity = {5, 6, 7};
            e.aux = 1;
        }
    }
    setEntities(w, list);
    SnapshotContent c = contentOf(w);
    fillInputs(c, {12, 12, 12, 12, 12, 12, 12, 12});
    std::vector<SimEvent> events;
    for (uint8_t i = 0; i < 32; ++i) {
        events.push_back(entityEvent(EventKind::EntityHitKart, s - i % 7, w.entities[i].id, i % 8));
    }
    setEvents(c, events);
    return c;
}

} // namespace kr::test::snapshot
