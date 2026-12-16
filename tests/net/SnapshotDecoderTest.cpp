// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The snapshot decoder (Task 14): part assembly and baselines, and what a hostile or broken peer can and cannot get
// through it (Review Focus 2): every rejection and range rule, the one-message rule, each section decoder on its own,
// and a fuzz of truncated and bit-flipped packets. The layout is in SnapshotLayoutTest.cpp, the limit in
// SnapshotLimitTest.cpp.
#include "core/Rng.hpp"
#include "net/model/BitPacking.hpp"
#include "net/model/SnapshotCodec.hpp"
#include "sim/Quantization.hpp"
#include "sim/WorldState.hpp"
#include "support/SnapshotTestPackets.hpp"

#include <algorithm>
#include <array>
#include <doctest/doctest.h>
#include <optional>
#include <utility>
#include <vector>

using namespace kr::net;
using namespace kr::sim;
using namespace kr::test::snapshot;

TEST_SUITE("net/snapshot") {
// ---- the decoder ----

TEST_CASE("parts assemble in any order, and parts of different ticks never complete each other")
{
    const SnapshotContent c = atTheCap(false);
    const SnapshotContent other = atTheCap(false, c.header.tick + 2);
    SnapshotParts a, b;
    REQUIRE(encodeFullSnapshot(c, a));
    REQUIRE(encodeFullSnapshot(other, b));
    REQUIRE(a.count == 2);
    REQUIRE(b.count == 2);
    SnapshotContent out;
    for (const std::array<int, 2> order : {std::array<int, 2>{0, 1}, std::array<int, 2>{1, 0}}) {
        SnapshotDecoder d;
        CHECK(d.decode(part(a, order[0]), out) == DecodeStatus::NeedOtherPart);
        CHECK(d.newestComplete() == kNoBaseline);
        CHECK(d.decode(part(a, order[1]), out) == DecodeStatus::Complete);
    }
    SnapshotDecoder d;
    CHECK(d.decode(part(a, 0), out) == DecodeStatus::NeedOtherPart);
    CHECK(d.decode(part(b, 1), out) ==
          DecodeStatus::NeedOtherPart); // part 1 of the next tick is not part 1 of this one
    CHECK(d.decode(part(a, 0), out) == DecodeStatus::NeedOtherPart); // a duplicate changes nothing
    CHECK(d.newestComplete() == kNoBaseline);
    CHECK(d.decode(part(a, 1), out) == DecodeStatus::Complete);
    CHECK(out.header.tick == c.header.tick);
    CHECK(d.decode(part(b, 0), out) == DecodeStatus::Complete); // and the other tick finishes with its own parts
    CHECK(out.header.tick == other.header.tick);
    CHECK(d.decode(part(b, 1), out) == DecodeStatus::Stale);
}

TEST_CASE("a delta needs its baseline, and an old snapshot is stale")
{
    Gen g(77);
    const QuantizedWorld w0 = randomWorld(g, 1000, 12);
    const QuantizedWorld w1 = evolveWorld(g, w0, 1010);
    SnapshotDecoder d;
    SnapshotContent out;
    const Delta first = encodeDelta(contentOf(w1), w0);
    REQUIRE(first.result.fits);
    CHECK(d.decode(first.packet(), out) == DecodeStatus::MissingBaseline); // nothing is held yet
    CHECK(d.newestComplete() == kNoBaseline);

    prime(d, contentOf(w0));
    CHECK(d.newestComplete() == 1000);
    CHECK(d.decode(first.packet(), out) == DecodeStatus::Complete);
    CHECK(d.newestComplete() == 1010);
    CHECK(d.decode(first.packet(), out) == DecodeStatus::Stale); // the same snapshot again

    const QuantizedWorld w2 = evolveWorld(g, w1, 1040);
    const Delta ahead = encodeDelta(contentOf(w2), w1);
    REQUIRE(ahead.result.fits);
    CHECK(d.decode(ahead.packet(), out) == DecodeStatus::Complete);
    SnapshotParts older;
    REQUIRE(encodeFullSnapshot(contentOf(w0), older));
    CHECK(d.decode(part(older, 0), out) == DecodeStatus::Stale);
    const Delta late = encodeDelta(contentOf(evolveWorld(g, w0, 1020)), w0);
    REQUIRE(late.result.fits);
    CHECK(d.decode(late.packet(), out) == DecodeStatus::Stale);
    CHECK(d.newestComplete() == 1040);

    // The ring holds 32 snapshots: 32 more, and the ones before are gone.
    std::vector<QuantizedWorld> worlds{w2};
    for (Tick t = 1042; t <= 1104; t += 2) {
        worlds.push_back(evolveWorld(g, worlds.back(), t));
        const Delta step = encodeDelta(contentOf(worlds.back()), worlds[worlds.size() - 2]);
        REQUIRE(step.result.fits);
        REQUIRE(d.decode(step.packet(), out) == DecodeStatus::Complete);
    }
    const QuantizedWorld w3 = evolveWorld(g, worlds.back(), 1106);
    const Delta toOldest = encodeDelta(contentOf(w3), worlds[1]); // tick 1042: the oldest of the 32 still held
    const Delta toGone = encodeDelta(contentOf(w3), w2);          // tick 1040: pushed out
    REQUIRE((toOldest.result.fits && toGone.result.fits));
    SnapshotDecoder gone = d;
    CHECK(gone.decode(toGone.packet(), out) == DecodeStatus::MissingBaseline);
    CHECK(gone.decode(toOldest.packet(), out) == DecodeStatus::Complete);
    CHECK(out.state == w3);
}

TEST_CASE("an even RNG increment is rejected, in a full snapshot and in a delta")
{
    Bits odd, even;
    rawPartZero(odd, 1000, 2, 1, 0, inactiveKart0);
    rawPartZero(even, 1000, 2, 2, 0, inactiveKart0);
    Bits entities;
    rawEntityPart(entities, 1000, 1, 2, 0, 0, {});
    CHECK(decodeTwoParts(odd, entities) == DecodeStatus::Complete);
    CHECK(decodeTwoParts(even, entities) == DecodeStatus::Malformed);

    Gen g(3);
    QuantizedWorld base = randomWorld(g, 500), cur = base;
    cur.tick = 510;
    for (const uint64_t inc : {uint64_t{3}, uint64_t{2}, uint64_t{0}, ~uint64_t{0}, ~uint64_t{0} - 1}) {
        cur.rngInc = inc;
        SnapshotDecoder d;
        prime(d, contentOf(base));
        const Delta enc = encodeDelta(contentOf(cur), base);
        REQUIRE(enc.result.fits);
        SnapshotContent out;
        CHECK(d.decode(enc.packet(), out) == ((inc & 1u) != 0 ? DecodeStatus::Complete : DecodeStatus::Malformed));
        CHECK(d.newestComplete() == ((inc & 1u) != 0 ? 510u : 500u)); // a rejected snapshot is not taken
    }
}

TEST_CASE("the decoder rejects what dequantize would trust")
{
    const auto status = [&](uint32_t total, std::vector<RawEntity> list, uint32_t partCount = 2) {
        Bits p0, p1;
        rawPartZero(p0, 1000, partCount, 1, 0, inactiveKart0);
        rawEntityPart(p1, 1000, 1, partCount, total, 0, list);
        return decodeTwoParts(p0, p1);
    };
    const RawEntity a{1, 0, 5, 1, {}}, b{1, 1, 5, 2, {}}, c{2, 0, 9, 3, {}}; // ids ascend: owner, then tick, then slot
    CHECK(status(3, {a, b, c}) == DecodeStatus::Complete);
    for (const uint32_t kind : {0u, 10u, 15u}) { // None and kinds nobody has: re-pin, M6 made 7-9 kinds (u4 since 4)
        RawEntity bad = b;
        bad.kind = kind;
        CHECK(status(3, {a, bad, c}) == DecodeStatus::Malformed);
    }
    for (const uint32_t kind : {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u}) { // a kind with a kindDef row is known (M6: 7-9)
        RawEntity good = b;
        good.kind = kind;
        CHECK(status(3, {a, good, c}) == DecodeStatus::Complete);
    }
    CHECK(status(3, {a, c, b}) == DecodeStatus::Malformed); // not in id order
    CHECK(status(3, {b, a, c}) == DecodeStatus::Malformed);
    CHECK(status(2, {a, a}) == DecodeStatus::Malformed); // one id twice
    CHECK(status(65, {}) == DecodeStatus::Malformed);    // more than 64 entities
    CHECK(status(127, {}) == DecodeStatus::Malformed);
    RawEntity future = a;
    future.age = 1001; // spawned before tick 0
    CHECK(status(1, {future}) == DecodeStatus::Malformed);
    CHECK(status(2, {a}) == DecodeStatus::Malformed); // the list is short of what the part said
    std::vector<RawEntity> sixtyFive;
    for (uint32_t i = 0; i < 65; ++i) {
        sixtyFive.push_back(RawEntity{static_cast<uint32_t>(i % 8), i / 8, 5, 1, {}});
    }
    CHECK(status(64, sixtyFive) == DecodeStatus::Malformed);

    for (uint32_t code = 0; code <= 15; ++code) { // lastAttacker: -1 (15) or a seat 0-7; 8-14 name no seat
        Bits p0, p1;
        rawPartZero(p0, 1000, 2, 1, 0, [&](Bits& bits) { activeKart0(bits, code); });
        rawEntityPart(p1, 1000, 1, 2, 0, 0, {});
        CHECK(decodeTwoParts(p0, p1) == (code <= 7 || code == 15 ? DecodeStatus::Complete : DecodeStatus::Malformed));
    }
    for (const uint32_t pc : {0u, 1u}) { // partCount is 2 or 3
        Bits p0;
        rawPartZero(p0, 1000, pc, 1, 0, inactiveKart0);
        SnapshotDecoder d;
        CHECK(decodeBytes(d, p0.bytes()) == DecodeStatus::Malformed);
    }
    Bits partThree; // part 3 of 2: the u2 part field is at bit 40
    rawPartZero(partThree, 1000, 2, 1, 0, inactiveKart0);
    partThree.buf[5] = static_cast<uint8_t>(partThree.buf[5] | 0x03);
    SnapshotDecoder d;
    CHECK(decodeBytes(d, partThree.bytes()) == DecodeStatus::Malformed);
}

TEST_CASE("an attacker or an entity spawned before tick 0, and a held run past the largest tick, are refused")
{
    Bits young, ok;
    rawPartZero(young, 1000, 2, 1, 0, [&](Bits& bits) { activeKart0(bits, 3, 1001); }); // hit before tick 0
    rawPartZero(ok, 1000, 2, 1, 0, [&](Bits& bits) { activeKart0(bits, 3, 1000); });
    Bits none;
    rawEntityPart(none, 1000, 1, 2, 0, 0, {});
    CHECK(decodeTwoParts(young, none) == DecodeStatus::Malformed);
    CHECK(decodeTwoParts(ok, none) == DecodeStatus::Complete);

    // Seat 0 holds 12 inputs from S + 1 + offset. At S = 0xFFFFFFF0 the last is at S + 12 + offset: tick 0xFFFFFFFF is
    // the largest there is, and one more would wrap to 0.
    const auto held = [](Tick s, uint32_t offset) {
        Bits b;
        partHeader(b, s, 0, 2).s(kLeadUnknown, 8).s(-128, 8).u(0, 16);
        b.u(0x01, 8).s(0, 8).s(0, 8).u(0, 3).u(0, 1).u(12, 4).u(offset, 6).s(0, 8).s(0, 8).u(0, 3);
        for (int i = 1; i < 12; ++i) {
            b.u(1, 1); // the same command again
        }
        b.u(0, 6).u64(1).u64(1);
        for (int i = 0; i < kPairCooldownCount; ++i) {
            b.u(0, 4);
        }
        zeroMatchBlock(b); // protocol 2
        for (int seat = 0; seat < kMaxKarts; ++seat) {
            b.u(0, 1);
        }
        return b;
    };
    const auto first = [&](const Bits& b) {
        SnapshotDecoder d;
        return decodeBytes(d, b.bytes());
    };
    CHECK(first(held(1000, 63)) == DecodeStatus::NeedOtherPart);
    CHECK(first(held(0xFFFFFFF0u, 0)) == DecodeStatus::NeedOtherPart);
    CHECK(first(held(0xFFFFFFF0u, 3)) == DecodeStatus::NeedOtherPart); // the last tick is 0xFFFFFFFF
    CHECK(first(held(0xFFFFFFF0u, 4)) == DecodeStatus::Malformed);
    CHECK(first(held(0xFFFFFFF0u, 63)) == DecodeStatus::Malformed);
}

TEST_CASE("entity parts that overlap, leave a gap or disagree about the total are refused")
{
    const RawEntity a{1, 0, 5, 1, {}}, b{1, 1, 5, 2, {}}, c{2, 0, 9, 3, {}}, d{2, 1, 9, 1, {}}; // ids ascend
    const auto status = [&](uint32_t total2, uint32_t first2, const std::vector<RawEntity>& second) {
        Bits p0, p1, p2;
        rawPartZero(p0, 1000, 3, 1, 0, inactiveKart0);
        rawEntityPart(p1, 1000, 1, 3, 3, 0, {a, b});
        rawEntityPart(p2, 1000, 2, 3, total2, first2, second);
        SnapshotDecoder dec;
        CHECK(decodeBytes(dec, p0.bytes()) == DecodeStatus::NeedOtherPart);
        CHECK(decodeBytes(dec, p1.bytes()) == DecodeStatus::NeedOtherPart);
        return decodeBytes(dec, p2.bytes());
    };
    CHECK(status(3, 2, {c}) == DecodeStatus::Complete);
    CHECK(status(3, 1, {b, c}) == DecodeStatus::Malformed); // entity 1 twice
    CHECK(status(3, 2, {}) == DecodeStatus::Malformed);     // entity 2 never
    CHECK(status(4, 2, {c, d}) == DecodeStatus::Malformed); // part 1 said 3 entities, part 2 says 4
    CHECK(status(3, 2, {c, d}) == DecodeStatus::Malformed); // past the total
    CHECK(status(3, 3, {c}) == DecodeStatus::Malformed);
}

TEST_CASE("each section decoder refuses on its own, behind the packet-level checks")
{
    for (const uint64_t inc : {uint64_t{1}, uint64_t{2}, uint64_t{0}}) { // an even PCG increment
        Bits b;
        b.u64(5).u64(inc);
        for (int i = 0; i < kPairCooldownCount; ++i) {
            b.u(0, 4);
        }
        zeroMatchBlock(b); // protocol 2: the match section ends with the block
        const auto bytes = b.bytes();
        BitReader r(bytes);
        QuantizedWorld w;
        CHECK(detail::readMatchState(r, nullptr, w) == ((inc & 1u) != 0));
    }
    for (const uint32_t code : {3u, 7u, 8u, 9u, 14u, 15u}) { // a lastAttacker that names no seat
        Bits b;
        activeKart0(b, code);
        for (int seat = 1; seat < kMaxKarts; ++seat) {
            b.u(0, 1);
        }
        const auto bytes = b.bytes();
        BitReader r(bytes);
        QuantizedWorld w;
        CHECK(detail::readKarts(r, nullptr, 1000, w) == (code <= 7 || code == 15));
    }
    // A delta that adds an id the baseline still has, or adds ids out of order, has no valid merge.
    QuantizedWorld base = worldAt(990);
    setEntities(base, {makeEntity(EntityKind::TestRocket, 1, 995, 0)});
    const auto delta = [&](const std::vector<RawEntity>& added) {
        Bits b;
        b.u(0, 7).u(0, 7).u(static_cast<uint32_t>(added.size()), 7);
        for (const RawEntity& e : added) {
            rawEntity(b, e);
        }
        const auto bytes = b.bytes();
        BitReader r(bytes);
        QuantizedWorld out = base;
        out.tick = 1000;
        return detail::readEntitiesDelta(r, 1000, base, out);
    };
    const RawEntity same{1, 0, 5, 1, {}}, after{1, 1, 5, 1, {}}, before{0, 3, 5, 1, {}};
    CHECK_FALSE(delta({same}));
    CHECK(delta({after}));
    CHECK(delta({before, after}));
    CHECK_FALSE(delta({after, before}));
    CHECK_FALSE(delta({after, after}));
}

TEST_CASE("the range rules: a position past 1,024 m and the newest-held-input offset")
{
    const Tick s = 400;
    // A baseline whose kart 0 stands at both ends of the s21 range, and a hand-built delta that moves it on by dx and
    // dy.
    QuantizedWorld base = worldAt(s - 10);
    base.karts[0] = kartAt(kPosLimit - 1, -kPosLimit, 0);
    const auto delta = [&](int32_t dx, int32_t dy, int ack) {
        Bits b;
        b.u(5, 8).u(s, 32).u(10, 7).s(kLeadUnknown, 8).s(ack, 8).u(0, 16).u(0, 8).u(0, 6);
        b.u(0, 1).u(0, 1).u(0, 1); // match state unchanged: RNG, cooldowns and (protocol 2) the match block
        b.u(1, 1).u(1, 1).u(1, 1); // seat 0: changed, active, position present
        b.u(1, 1).s(dx, 12).u(1, 1).s(dy, 12).u(1, 1).s(0, 12);
        for (int group = 0; group < 7; ++group) {
            b.u(0, 1);
        }
        for (int seat = 1; seat < kMaxKarts; ++seat) {
            b.u(0, 1);
        }
        return b.u(0, 7).u(0, 7).u(0, 7).bytes();
    };
    const auto status = [&](const std::vector<uint8_t>& bytes) {
        SnapshotDecoder d;
        prime(d, contentOf(base));
        return decodeBytes(d, bytes);
    };
    CHECK(status(delta(-1, 1, -128)) == DecodeStatus::Complete); // 1,023.999 m less a code, and -1,024 m plus one
    CHECK(status(delta(0, 0, -128)) == DecodeStatus::Complete);
    CHECK(status(delta(1, 0, -128)) == DecodeStatus::Malformed);  // +1,024 m
    CHECK(status(delta(0, -1, -128)) == DecodeStatus::Malformed); // -1,024.001 m
    CHECK(status(delta(2047, -2048, -128)) == DecodeStatus::Malformed);

    // The newest held input: -127 and 127 are ticks around S, and -128 is none.
    for (const int ack : {-127, 0, 127}) {
        CHECK(status(delta(0, 0, ack)) == DecodeStatus::Complete);
    }
    // -128 means none even with held inputs in the packet, because they may belong to bot seats: a client that has sent
    // nothing yet is told "none" in the very snapshots that carry the bots' plans (Task 20).
    QuantizedWorld next = base;
    next.tick = s;
    SnapshotContent bots = contentOf(next);
    bots.header.ackedInputTick = std::nullopt;
    bots.inputs.occupiedSeats = 0x02;
    bots.inputs.held[1] = churn(s + 1, 12);
    bots.inputs.appliedAtTick[1] = {cmd(1, 2), false};
    SnapshotContent back;
    REQUIRE(roundTrip(bots, base, back) == DecodeStatus::Complete);
    CHECK_FALSE(back.header.ackedInputTick.has_value());
    CHECK(back.inputs.held[1].count == 12);

    // An offset that reaches before tick 0 names no tick.
    Bits early;
    early.u(5, 8).u(8, 32).u(2, 7).s(0, 8).s(-127, 8).u(0, 16);
    SnapshotDecoder young;
    prime(young, contentOf(worldAt(6)));
    CHECK(decodeBytes(young, early.bytes()) == DecodeStatus::Malformed);
}

TEST_CASE("a snapshot is exactly one message, and a header has to make sense")
{
    Bits p0;
    rawPartZero(p0, 1000, 2, 1, 0, inactiveKart0);
    SnapshotDecoder d;
    CHECK(decodeBytes(d, p0.bytes()) == DecodeStatus::NeedOtherPart);
    std::vector<uint8_t> longer = p0.bytes();
    longer.push_back(0);
    CHECK(decodeBytes(d, longer) == DecodeStatus::Malformed); // a byte too many
    longer = p0.bytes();
    longer.back() = static_cast<uint8_t>(longer.back() | 0x80); // a stray bit in the padding of the last byte
    CHECK(((p0.n % 8 == 0) || decodeBytes(d, longer) == DecodeStatus::Malformed));
    CHECK(decodeBytes(d, {}) == DecodeStatus::Malformed);
    CHECK(decodeBytes(d, {7, 0, 0, 0, 0}) == DecodeStatus::Malformed); // an InputRelay is not a snapshot
    CHECK(decodeBytes(d, {0}) == DecodeStatus::Malformed);
    CHECK(decodeBytes(d, {5}) == DecodeStatus::Malformed);
    CHECK(decodeBytes(d, {6, 0xE8, 0x03}) == DecodeStatus::Malformed); // cut inside the header

    // A delta's S - baseline: even, 2 to 126. Patched into a real packet, a good one reaches the baseline lookup (which
    // finds nothing at that tick) and the others are refused before it.
    Gen g(5);
    const QuantizedWorld w0 = randomWorld(g, 1000, 8);
    const QuantizedWorld w1 = evolveWorld(g, w0, 1010);
    const Delta real = encodeDelta(contentOf(w1), w0);
    REQUIRE(real.result.fits);
    for (const uint32_t age : {0u, 1u, 2u, 3u, 10u, 11u, 12u, 125u, 126u, 127u}) {
        std::vector<uint8_t> bytes(real.packet().begin(), real.packet().end());
        for (uint32_t bit = 0; bit < 7; ++bit) { // the u7 sits at bit 40
            bytes[(40 + bit) / 8] = static_cast<uint8_t>((bytes[(40 + bit) / 8] & ~(1u << ((40 + bit) % 8))) |
                                                         (((age >> bit) & 1u) << ((40 + bit) % 8)));
        }
        SnapshotDecoder dec;
        prime(dec, contentOf(w0));
        const bool valid = age >= 2 && age <= 126 && age % 2 == 0;
        const DecodeStatus st = decodeBytes(dec, bytes);
        CHECK(st ==
              (age == 10 ? DecodeStatus::Complete : (valid ? DecodeStatus::MissingBaseline : DecodeStatus::Malformed)));
    }
    Bits last;
    last.u(5, 8).u(kNoBaseline, 32).u(2, 7).s(0, 8).s(-128, 8).u(0, 16); // the tick that means "no baseline"
    SnapshotDecoder dec;
    CHECK(decodeBytes(dec, last.bytes()) == DecodeStatus::Malformed);
}

TEST_CASE("fuzz: truncated and bit-flipped snapshots are Malformed or valid, never a crash")
{
    Gen g(0xF022);
    struct Seed {
        SnapshotDecoder primed;
        std::vector<std::vector<uint8_t>> packets;
    };
    std::vector<Seed> seeds;
    for (int i = 0; i < 12; ++i) {
        const Tick baseTick = 5000 + 2 * g.below(1000);
        const QuantizedWorld base = randomWorld(g, baseTick);
        const QuantizedWorld cur = evolveWorld(g, base, baseTick + 2 * (1 + g.below(30)));
        const SnapshotContent c = randomContent(g, cur);
        Seed seed;
        prime(seed.primed, contentOf(base));
        const Delta delta = encodeDelta(c, base);
        if (delta.result.fits) {
            seed.packets.emplace_back(delta.packet().begin(), delta.packet().end());
        }
        SnapshotParts parts;
        REQUIRE(encodeFullSnapshot(c, parts));
        for (int p = 0; p < parts.count; ++p) {
            seed.packets.emplace_back(part(parts, p).begin(), part(parts, p).end());
        }
        seeds.push_back(std::move(seed));
    }
    std::array<size_t, 5> counts{};
    for (int i = 0; i < 10000; ++i) {
        const Seed& seed = seeds[g.below(static_cast<uint32_t>(seeds.size()))];
        std::vector<uint8_t> bytes = seed.packets[g.below(static_cast<uint32_t>(seed.packets.size()))];
        switch (g.below(4)) {
        case 0:
            bytes.resize(g.below(static_cast<uint32_t>(bytes.size()) + 1));
            break;
        case 1:
            bytes.push_back(static_cast<uint8_t>(g.u32()));
            [[fallthrough]];
        default:
            for (uint32_t flips = 1 + g.below(6); flips > 0 && !bytes.empty(); --flips) {
                bytes[g.below(static_cast<uint32_t>(bytes.size()))] ^= static_cast<uint8_t>(1u << g.below(8));
            }
        }
        SnapshotDecoder d = seed.primed;
        SnapshotContent out;
        const DecodeStatus st = d.decode(bytes, out);
        ++counts[static_cast<size_t>(st)];
        if (st == DecodeStatus::Complete) { // what decode lets through, dequantize and the encoder can take
            CHECK(detail::validWorld(out.state));
            WorldState world;
            dequantize(out.state, world);
        }
    }
    CHECK(counts[static_cast<size_t>(DecodeStatus::Malformed)] > 500);
    CHECK(counts[static_cast<size_t>(DecodeStatus::Complete)] > 100);
    MESSAGE("fuzz: " << counts[0] << " complete, " << counts[1] << " need a part, " << counts[2]
                     << " missing a baseline, " << counts[3] << " malformed, " << counts[4] << " stale");
}

// ---- every count and length the decoder reads is checked before it indexes (Review Focus 2) ----

TEST_CASE("each count field refuses its first illegal value")
{
    const Tick s = 400;
    const uint32_t age = 10;
    const QuantizedWorld empty = worldAt(s - age);
    const auto delta = [&](auto inputs, auto events, auto entities, const QuantizedWorld& base) {
        Bits b;
        rawDelta(b, s, age, inputs, events, entities);
        SnapshotDecoder d;
        prime(d, contentOf(base));
        return decodeBytes(d, b.bytes());
    };
    const auto verdict = [](bool legal) { return legal ? DecodeStatus::Complete : DecodeStatus::Malformed; };

    for (const uint32_t n :
         {0u, 12u, 13u, 14u, 15u}) { // heldCount is a u4, and 12 is the most an InputUp or a seat holds
        CAPTURE(n);
        CHECK(delta(heldRun(n), noEvents, noEntities, empty) == verdict(n <= 12));
    }
    for (const uint32_t n :
         {0u, 32u, 33u, 40u, 63u}) { // the event count is a u6, and 32 is the most a snapshot carries
        CAPTURE(n);
        CHECK(delta(noInputs, bumps(n, n), noEntities, empty) == verdict(n <= 32));
    }
    const auto aged = [](uint32_t ticks) { return [=](Bits& b) { b.u(1, 6).u(1, 4).u(ticks, 10).u(1, 3).u(2, 3); }; };
    CHECK(delta(noInputs, aged(s), noEntities, empty) == DecodeStatus::Complete);      // an event of tick 0
    CHECK(delta(noInputs, aged(s + 1), noEntities, empty) == DecodeStatus::Malformed); // of the tick before it
    CHECK(delta(noInputs, aged(1023), noEntities, empty) == DecodeStatus::Malformed);

    for (const uint32_t n :
         {0u, 64u, 65u, 100u, 127u}) { // entities added: the table holds 64, whatever the baseline had
        CAPTURE(n);
        CHECK(delta(noInputs, noEvents, entityDelta(0, 0, ascending(n)), empty) == verdict(n <= 64));
    }
    CHECK(delta(noInputs, noEvents, entityDelta(127, 0, {}), empty) == DecodeStatus::Malformed);
    CHECK(delta(noInputs, noEvents, entityDelta(0, 127, {}), empty) == DecodeStatus::Malformed);

    // Against a baseline of 64: all removed, or all changed, is fine; more is not; and 64 kept leave no room to add.
    QuantizedWorld full = worldAt(s - age);
    std::vector<QuantizedEntity> list;
    for (uint8_t i = 0; i < 64; ++i) {
        list.push_back(makeEntity(EntityKind::TestMine, i / 32, 300, i % 32));
    }
    setEntities(full, list);
    for (const uint32_t n : {64u, 65u, 127u}) {
        CAPTURE(n);
        CHECK(delta(noInputs, noEvents, entityDelta(n, 0, {}), full) == verdict(n <= 64));
        CHECK(delta(noInputs, noEvents, entityDelta(0, n, {}), full) == verdict(n <= 64));
    }
    CHECK(delta(noInputs, noEvents, entityDelta(0, 0, ascending(1)), full) == DecodeStatus::Malformed); // 65 in all
    CHECK(delta(noInputs, noEvents, entityDelta(1, 0, ascending(1)), full) == DecodeStatus::Complete);  // 64 in all

    // An entity part's total is a u7 too, and a part that says more than 64 never gets to place its entities.
    const std::vector<std::pair<uint32_t, uint32_t>> parts{{64, 64}, {65, 65}, {65, 100}, {127, 100}, {127, 127}};
    for (const auto& [total, count] : parts) {
        CAPTURE(total);
        CAPTURE(count);
        Bits p0, p1;
        rawPartZero(p0, s, 2, 1, 0, inactiveKart0);
        rawEntityPart(p1, s, 1, 2, total, 0, ascending(count));
        CHECK(decodeTwoParts(p0, p1) == verdict(total <= 64));
    }
}

TEST_CASE("a snapshot is exactly one message at every bit alignment, as a delta and as an entity part")
{
    const Tick s = 400;
    const QuantizedWorld empty = worldAt(s - 10);
    const auto asDelta = [&](const std::vector<uint8_t>& bytes) {
        SnapshotDecoder d;
        prime(d, contentOf(empty));
        return decodeBytes(d, bytes);
    };
    const auto asEntityPart = [&](const std::vector<uint8_t>& bytes) {
        Bits p0;
        rawPartZero(p0, s, 2, 1, 0, inactiveKart0);
        SnapshotDecoder d;
        REQUIRE(decodeBytes(d, p0.bytes()) == DecodeStatus::NeedOtherPart);
        return decodeBytes(d, bytes);
    };
    std::array<bool, 8> seen{};
    const auto check = [&](const Bits& b, const auto& status) {
        seen[b.n % 8] = true;
        CAPTURE(b.n);
        const std::vector<uint8_t> good = b.bytes();
        CHECK(status(good) == DecodeStatus::Complete);
        std::vector<uint8_t> longer = good;
        longer.push_back(0); // one zero byte too many, whatever the alignment of the end of the message
        CHECK(status(longer) == DecodeStatus::Malformed);
        if (b.n % 8 != 0) {
            std::vector<uint8_t> stray = good;
            stray.back() = static_cast<uint8_t>(stray.back() | 0x80); // a set bit in the padding of the last byte
            CHECK(status(stray) == DecodeStatus::Malformed);
        }
    };
    // Re-pin, protocol 4: a bump is 20 bits, which gives two alignments, so k wrecks (25 bits) give all eight.
    const auto wrecks = [](uint32_t n) {
        return [n](Bits& b) {
            b.u(n, 6);
            for (uint32_t i = 0; i < n; ++i) {
                b.u(6, 4).u(0, 10).u(1, 3).u(8, 4).u(5, 4); // KartWrecked: seat 1, no credit, Void
            }
        };
    };
    for (uint32_t k = 0; k < 8; ++k) {
        Bits b;
        rawDelta(b, s, 10, noInputs, wrecks(k), noEntities);
        check(b, asDelta);
    }
    CHECK(std::ranges::all_of(seen, [](bool b) { return b; }));
    seen = {};
    for (uint32_t k = 0; k < 8; ++k) { // an entity is 128 bits
        Bits b;
        rawEntityPart(b, s, 1, 2, k, 0, ascending(k));
        check(b, asEntityPart);
    }
    // Re-pin, protocol 4: every full entity is now a whole number of bytes (128, + 48 moving, + 16 with an aux), so an
    // entity part always ends 1 bit into its last byte (65 + 8k bits): that one alignment, and its padding, are
    // checked.
    CHECK(seen == std::array<bool, 8>{false, true, false, false, false, false, false, false});
}

TEST_CASE("a third tick with two assemblies in progress evicts the oldest, and an older part is stale")
{
    const auto partsAt = [](Tick t) {
        SnapshotParts p;
        REQUIRE(encodeFullSnapshot(contentOf(worldAt(t)), p));
        REQUIRE(p.count == 2);
        return p;
    };
    const SnapshotParts a = partsAt(100), b = partsAt(102), c = partsAt(104);
    SnapshotDecoder d;
    SnapshotContent out;
    CHECK(d.decode(part(a, 0), out) == DecodeStatus::NeedOtherPart);
    CHECK(d.decode(part(b, 0), out) == DecodeStatus::NeedOtherPart);
    CHECK(d.decode(part(c, 0), out) == DecodeStatus::NeedOtherPart); // no free slot: tick 100, the oldest, makes way
    CHECK(d.decode(part(a, 1), out) == DecodeStatus::Stale);         // older than both that are in progress
    CHECK(d.decode(part(b, 1), out) == DecodeStatus::Complete);      // and the newer two were both kept
    CHECK(out.header.tick == 102);
    CHECK(d.decode(part(c, 1), out) == DecodeStatus::Complete);
    CHECK(out.header.tick == 104);
}

TEST_CASE("the newest-held-input offset names a tick from 0 to 0xFFFFFFFE, and nothing else")
{
    // A good header gets as far as the baseline lookup, which finds nothing: MissingBaseline. A bad one is Malformed.
    const auto header = [](Tick s, int ack) {
        Bits b;
        b.u(5, 8).u(s, 32).u(2, 7).s(0, 8).s(ack, 8).u(0, 16);
        SnapshotDecoder d;
        return decodeBytes(d, b.bytes());
    };
    CHECK(header(0xFFFFFFF0u, 14) == DecodeStatus::MissingBaseline);   // tick 0xFFFFFFFE, the largest a tick can be
    CHECK(header(0xFFFFFFF0u, 15) == DecodeStatus::Malformed);         // 0xFFFFFFFF is "no baseline"
    CHECK(header(0xFFFFFFF0u, 127) == DecodeStatus::Malformed);        // past the end of the tick range
    CHECK(header(0xFFFFFFF0u, -128) == DecodeStatus::MissingBaseline); // none, whatever S is
    CHECK(header(127, -127) == DecodeStatus::MissingBaseline);         // tick 0
    CHECK(header(126, -127) == DecodeStatus::Malformed);               // tick -1
}
} // TEST_SUITE("net/snapshot")
