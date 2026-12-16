// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The snapshot codec's bit-level layout (Task 14): a delta and a full snapshot's parts pinned field by field against an
// independent writer, the relative ticks, the posD boundary, 2,000 random (baseline, current) pairs that decode
// exactly, and the entity cases (traps at rest cost nothing, an id kept under another kind). The packet limit is in
// SnapshotLimitTest.cpp, the decoder in SnapshotDecoderTest.cpp.
#include "net/model/SnapshotCodec.hpp"
#include "support/SnapshotTestPackets.hpp"

#include <doctest/doctest.h>
#include <optional>
#include <vector>

using namespace kr::net;
using namespace kr::sim;
using namespace kr::test::snapshot;

TEST_SUITE("net/snapshot") {
// ---- the layout, pinned ----

TEST_CASE("a delta's layout is pinned bit for bit")
{
    const Tick s = 1010;
    QuantizedWorld base = worldAt(1000);
    base.karts[0] = kartAt(100, 200, 300);
    base.karts[3] = kartAt(-9, -8, -7);
    QuantizedEntity rocket = makeEntity(EntityKind::TestRocket, 1, 990, 0);
    rocket.position = {1000, 2000, 3000};
    rocket.velocity = {256, 0, -256};
    rocket.ticksLeft = 100;
    QuantizedEntity mine = makeEntity(EntityKind::TestMine, 2, 900, 1);
    mine.position = {5, 6, 7};
    setEntities(base, {rocket, mine});

    QuantizedWorld cur = base;
    cur.tick = s;
    cur.rngState = 0x1122334455667788ull;
    cur.pairCooldown[0] = 15, cur.pairCooldown[27] = 3;
    cur.karts[0].position = {105, 3200, 300}; // x and z in a posD, y absolute
    cur.karts[0].health = 90;
    cur.karts[0].lastAttacker = 3, cur.karts[0].lastAttackTick = 1005;
    cur.karts[5] = QuantizedKart{};
    cur.karts[5].active = 1, cur.karts[5].position = {1, -2, 3}, cur.karts[5].flags = 1, cur.karts[5].health = 100;
    cur.karts[5].lastAttacker = -1;
    QuantizedEntity rocketNow = later(rocket, 10);
    rocketNow.position[0] += 10;
    rocketNow.aux = 7;
    QuantizedEntity bouncer = makeEntity(EntityKind::TestBouncer, 0, 1010, 0);
    bouncer.position = {-1, 2, -3};
    bouncer.ticksLeft = 600, bouncer.aux = 9, bouncer.bounces = 1, bouncer.flags = 2;
    setEntities(cur, {rocketNow, bouncer});

    SnapshotContent c = contentOf(cur);
    c.header.inputLead = -3, c.header.ackedInputTick = s + 2, c.header.echoTimeMs = 0xBEEF;
    c.inputs.occupiedSeats = 0x21;
    c.inputs.appliedAtTick[0] = {cmd(100, -50, kFireHeld | kFirePressed), false};
    c.inputs.held[0].firstTick = s + 1;
    c.inputs.held[0].cmds[0] = cmd(10, 127), c.inputs.held[0].cmds[1] = cmd(10, 127), c.inputs.held[0].count = 2;
    c.inputs.appliedAtTick[5] = {cmd(-127, 0, kFireReleased, 200), true};
    setEvents(c, {bumpEvent(1007, 2, 6), entityEvent(EventKind::EntitySpawned, 1010, bouncer.id),
                  entityEvent(EventKind::EntityHitKart, 1009, rocket.id, 5)});

    Bits e; // the expected packet, field by field
    e.u(5, 8).u(s, 32).u(10, 7).s(-3, 8).s(2, 8).u(0xBEEF, 16);
    e.u(0x21, 8);
    e.s(100, 8).s(-50, 8).u(3, 3).u(0, 1).u(2, 4).u(0, 6).s(10, 8).s(127, 8).u(0, 3).u(1, 1);
    e.s(-127, 8).s(0, 8).u(4, 3).u(200, 8).u(1, 1).u(0, 4);
    e.u(3, 6); // re-pin, protocol 4: each event's kind is a u4
    e.u(1, 4).u(3, 10).u(2, 3).u(6, 3);
    e.u(2, 4).u(0, 10).u(0, 3).u(1010, 16).u(0, 8);
    e.u(4, 4).u(1, 10).u(5, 3).u(1, 3).u(990, 16).u(0, 8);
    e.u(1, 1).u64(cur.rngState).u64(cur.rngInc);
    e.u(1, 1);
    for (int i = 0; i < kPairCooldownCount; ++i) {
        e.u(i == 0 ? 15 : (i == 27 ? 3 : 0), 4);
    }
    e.u(0, 1);                                                       // re-pin, protocol 2: the match block, unchanged
    e.u(1, 1).u(1, 1);                                               // seat 0: changed, active
    e.u(1, 1).u(1, 1).s(5, 12).u(0, 1).s(3200, 21).u(1, 1).s(0, 12); // position
    e.u(0, 1).u(0, 1).u(0, 1).u(0, 1).u(0, 1).u(0, 1);               // orientation .. timers unchanged
    e.u(1, 1).u(90, 8).u(1, 8).u(3, 8).u(3, 4).u(5, 16);             // combat
    e.u(0, 1).u(0, 1).u(0, 1).u(0, 1);                               // seats 1-4
    e.u(1, 1).u(1, 1);                                               // seat 5: changed, active
    e.u(1, 1).u(1, 1).s(1, 12).u(1, 1).s(-2, 12).u(1, 1).s(3, 12);
    e.u(0, 1).u(0, 1).u(0, 1).u(0, 1).u(1, 1).u(1, 8).u(0, 1).u(0, 8).u(0, 1);
    e.u(1, 1).u(100, 8).u(0, 8).u(0, 8).u(15, 4);
    e.u(0, 1).u(0, 1); // seats 6, 7
    e.u(1, 7).u(1, 6); // removed: the mine, baseline index 1
    e.u(1, 7)
        .u(0, 6)
        .u(1, 1)
        .u(1, 1)
        .s(10, 12)
        .u(1, 1)
        .s(0, 12)
        .u(1, 1)
        .s(0, 12)
        .u(0, 1)
        .u(0, 1)
        .u(1, 1)
        .u(7, 16)
        .u(0, 8)
        .u(0, 8);
    e.u(1, 7) // re-pin, protocol 4: the new entity's kind is a u4
        .u(0, 3)
        .u(0, 8)
        .u(0, 16)
        .u(2, 4)
        .s(-1, 21)
        .s(2, 21)
        .s(-3, 21)
        .u(1, 1)
        .u(600, 16)
        .u(0, 1)
        .u(9, 16)
        .u(1, 8)
        .u(2, 8);

    const Delta d = encodeDelta(c, base);
    REQUIRE(d.result.fits);
    CHECK(d.result.eventsWritten == 3);
    CHECK(d.result.size == e.bytes().size());
    CHECK(std::vector<uint8_t>(d.packet().begin(), d.packet().end()) == e.bytes());
    CHECK(deltaBits(c, base, 3) == e.n);

    SnapshotContent back;
    REQUIRE(roundTrip(c, base, back) == DecodeStatus::Complete);
    CHECK(sameContent(back, c));
    CHECK(back.header.baselineTick == 1000);
    CHECK(back.events[1].seatA == 0); // rebuilt from the id: the owner of the bouncer
    CHECK(back.events[1].seatB == kNoSeat);
}

TEST_CASE("a full snapshot's parts are pinned bit for bit")
{
    const Tick s = 2000;
    QuantizedWorld w = worldAt(s);
    w.karts[1] = kartAt(-3, 4, -5);
    w.karts[1].lastAttacker = 6, w.karts[1].lastAttackTick = 1990;
    QuantizedEntity bouncer = makeEntity(EntityKind::TestBouncer, 4, 1500, 2);
    bouncer.position = {7, -8, 9};
    bouncer.velocity = {-1, 2, -3};
    bouncer.ticksLeft = 70, bouncer.aux = 5, bouncer.bounces = 2, bouncer.flags = 1;
    setEntities(w, {bouncer});
    SnapshotContent c = contentOf(w);
    c.header.inputLead = kLeadUnknown, c.header.ackedInputTick = std::nullopt, c.header.echoTimeMs = 9;
    setEvents(c, {entityEvent(EventKind::EntityEvicted, 1999, bouncer.id)});

    Bits p0;
    partHeader(p0, s, 0, 2).s(-128, 8).s(-128, 8).u(9, 16).u(0, 8);
    p0.u(1, 6).u(5, 4).u(1, 10).u(4, 3).u(1500, 16).u(2, 8); // re-pin, protocol 4: the event's kind is a u4
    p0.u64(w.rngState).u64(w.rngInc);
    for (int i = 0; i < kPairCooldownCount; ++i) {
        p0.u(0, 4);
    }
    zeroMatchBlock(p0); // re-pin, protocol 2: the match block in full, all-zero
    p0.u(0, 1).u(1, 1); // seat 0 empty, seat 1 active
    p0.s(-3, 21).s(4, 21).s(-5, 21).u(0x12345678, 32);
    p0.s(1, 16).s(2, 16).s(3, 16).s(4, 16).s(5, 16).s(6, 16);
    p0.u(10, 12).u(20, 12).u(30, 12).u(40, 12).u(0x11, 8).u(0, 1).u(2, 8);
    p0.u(7, 16);
    for (int i = 1; i < 10; ++i) {
        p0.u(0, 16);
    }
    p0.u(100, 8).u(1, 8).u(3, 8).u(6, 4).u(10, 16);
    for (int seat = 2; seat < kMaxKarts; ++seat) {
        p0.u(0, 1);
    }
    Bits p1;
    partHeader(p1, s, 1, 2).u(1, 7).u(0, 7).u(1, 7); // re-pin, protocol 4: the entity's kind is a u4
    p1.u(4, 3).u(2, 8).u(500, 16).u(2, 4).s(7, 21).s(-8, 21).s(9, 21).u(0, 1).s(-1, 16).s(2, 16).s(-3, 16).u(70, 16);
    p1.u(0, 1).u(5, 16).u(2, 8).u(1, 8);

    SnapshotParts parts;
    REQUIRE(encodeFullSnapshot(c, parts));
    REQUIRE(parts.count == 2);
    CHECK(parts.eventsWritten == 1);
    CHECK(std::vector<uint8_t>(part(parts, 0).begin(), part(parts, 0).end()) == p0.bytes());
    CHECK(std::vector<uint8_t>(part(parts, 1).begin(), part(parts, 1).end()) == p1.bytes());

    SnapshotDecoder d;
    SnapshotContent back;
    CHECK(d.decode(part(parts, 1), back) == DecodeStatus::NeedOtherPart);
    CHECK(d.decode(part(parts, 0), back) == DecodeStatus::Complete);
    CHECK(sameContent(back, c));
    CHECK(back.header.baselineTick == kNoBaseline);
    CHECK(d.newestComplete() == s);
}

TEST_CASE("an event's age, the held offsets, the ack and the baseline offset round trip at a large tick")
{
    const Tick s = 100000;
    QuantizedWorld base = worldAt(s - 126);
    QuantizedWorld cur = base;
    cur.tick = s;
    SnapshotContent c = contentOf(cur);
    c.inputs.occupiedSeats = 0x03;
    c.inputs.held[0] = churn(s + 1, 12);
    c.inputs.held[1] = churn(s + 64, 12, 3); // the furthest start the u6 offset holds
    c.inputs.appliedAtTick[1] = {cmd(5, 6), true};
    setEvents(c, {bumpEvent(s, 1, 2), bumpEvent(s - 1, 1, 2), bumpEvent(s - 511, 3, 4), bumpEvent(s - 1023, 5, 6)});
    for (const std::optional<Tick> ack :
         {std::optional<Tick>(s - 127), std::optional<Tick>(s + 127), std::optional<Tick>(s), std::optional<Tick>()}) {
        c.header.ackedInputTick = ack;
        SnapshotContent back;
        REQUIRE(roundTrip(c, base, back) == DecodeStatus::Complete);
        CHECK(sameContent(back, c));
        CHECK(back.header.baselineTick == s - 126);
        CHECK(back.events[3].tick == s - 1023);
    }
}

TEST_CASE("a position delta of 2 m either way is small and one more is absolute, and the bits show it")
{
    QuantizedWorld base = worldAt(100);
    base.karts[0] = kartAt(0, 0, 0);
    const auto bitsFor = [&](int32_t x) {
        QuantizedWorld cur = base;
        cur.tick = 102;
        cur.karts[0].position[0] = x;
        SnapshotContent back;
        REQUIRE(roundTrip(contentOf(cur), base, back) == DecodeStatus::Complete);
        CHECK(back.state.karts[0].position[0] == x);
        return deltaBits(contentOf(cur), base, 0);
    };
    // An axis is 13 bits as a delta (u1 small, s12) and 22 as an absolute value (u1, s21): 9 bits dearer.
    CHECK(bitsFor(2048) == bitsFor(2047) + 9);
    CHECK(bitsFor(-2049) == bitsFor(-2048) + 9);
    CHECK(bitsFor(-2048) == bitsFor(2047));
    CHECK(bitsFor(kPosLimit - 1) == bitsFor(2048));
}

// ---- round trips ----

TEST_CASE("2,000 random pairs decode exactly, as deltas and as full snapshots")
{
    Gen g(0x5A17);
    size_t deltaBytes = 0, fullBytes = 0;
    for (int i = 0; i < 2000; ++i) {
        CAPTURE(i);
        const Tick baseTick = 70000 + 2 * g.below(150000);
        const QuantizedWorld base = randomWorld(g, baseTick);
        const QuantizedWorld cur = evolveWorld(g, base, baseTick + 2 * (1 + g.below(63)));
        const SnapshotContent c = randomContent(g, cur);

        SnapshotDecoder d;
        prime(d, contentOf(base));
        const Delta enc = encodeDelta(c, base);
        SnapshotParts parts;
        REQUIRE(encodeFullSnapshot(c, parts));
        for (int p = 0; p < parts.count; ++p) {
            CHECK(parts.sizes[static_cast<size_t>(p)] <= kMaxPacketPayload);
        }
        fullBytes += parts.sizes[0] + parts.sizes[1] + parts.sizes[2];
        if (!enc.result.fits) {
            continue; // an oversize delta is sent as full parts, below
        }
        CHECK(enc.result.size <= kMaxPacketPayload);
        CHECK(enc.result.size == (deltaBits(c, base, enc.result.eventsWritten) + 7) / 8);
        deltaBytes += enc.result.size;
        SnapshotContent back;
        REQUIRE(d.decode(enc.packet(), back) == DecodeStatus::Complete);
        SnapshotContent expected = c;
        expected.eventCount = enc.result.eventsWritten;
        CHECK(sameContent(back, expected));
        CHECK(back.header.baselineTick == base.tick);
        CHECK(d.newestComplete() == cur.tick);

        SnapshotDecoder fresh;
        SnapshotContent fullBack;
        DecodeStatus status{};
        for (int p = parts.count - 1; p >= 0; --p) {
            status = fresh.decode(part(parts, p), fullBack);
        }
        REQUIRE(status == DecodeStatus::Complete);
        SnapshotContent fullExpected = c;
        fullExpected.eventCount = parts.eventsWritten;
        CHECK(sameContent(fullBack, fullExpected));
    }
    MESSAGE("mean delta " << deltaBytes / 2000 << " B, mean full snapshot " << fullBytes / 2000
                          << " B (random worlds)");
}

TEST_CASE("a surviving entity keeps its place without a byte: traps at rest send nothing")
{
    const Tick baseTick = 5000, s = 5012;
    QuantizedWorld base = worldAt(baseTick), cur = base;
    cur.tick = s;
    base.karts[0] = kartAt(0, 0, 0);
    cur.karts[0] = changedKart(base.karts[0]);
    std::vector<QuantizedEntity> a{mover(EntityKind::TestRocket, 0, 4990, 0, 10)}, b{moved(a[0])};
    b[0] = later(b[0], 12);
    QuantizedWorld none = base, noneNow = cur;
    setEntities(none, a);
    setEntities(noneNow, b);

    std::vector<QuantizedEntity> traps;
    for (uint8_t i = 0; i < 24; ++i) {
        QuantizedEntity m = makeEntity(EntityKind::TestMine, static_cast<uint8_t>(i % 8), 4000, i);
        m.position = {i * 1000, 0, -i * 500};
        traps.push_back(m);
    }
    for (uint8_t i = 0; i < 8; ++i) {
        QuantizedEntity t = makeEntity(EntityKind::TestTurret, i, 4100, 30);
        t.position = {-i * 300, 5, i * 700};
        t.aux = 3;
        traps.push_back(t);
    }
    QuantizedWorld withBase = none, withCur = noneNow;
    std::vector<QuantizedEntity> baseList = a, curList = b;
    for (const QuantizedEntity& t : traps) {
        baseList.push_back(t);
        curList.push_back(later(t, 12)); // at rest: only the countdown moved, which the decoder predicts
    }
    setEntities(withBase, baseList);
    setEntities(withCur, curList);

    const Delta without = encodeDelta(contentOf(noneNow), none);
    const Delta with = encodeDelta(contentOf(withCur), withBase);
    REQUIRE((without.result.fits && with.result.fits));
    CHECK(with.result.size == without.result.size);
    CHECK(deltaBits(contentOf(withCur), withBase, 0) == deltaBits(contentOf(noneNow), none, 0));
    SnapshotContent back;
    REQUIRE(roundTrip(contentOf(withCur), withBase, back) == DecodeStatus::Complete);
    CHECK(back.state == withCur);

    // An entity that does not follow the prediction costs, and a counter that was reset arrives as it is.
    QuantizedWorld reset = withCur;
    curList.back().ticksLeft = 599;
    setEntities(reset, curList);
    CHECK(deltaBits(contentOf(reset), withBase, 0) > deltaBits(contentOf(withCur), withBase, 0));
    REQUIRE(roundTrip(contentOf(reset), withBase, back) == DecodeStatus::Complete);
    CHECK(back.state == reset);
}

TEST_CASE("an id kept under another kind is a removal and an addition, and decodes exactly")
{
    QuantizedWorld base = worldAt(800), cur = base;
    cur.tick = 806;
    QuantizedEntity before = mover(EntityKind::TestRocket, 2, 790, 1, 40);
    QuantizedEntity after = later(before, 6);
    after.kind = static_cast<uint8_t>(EntityKind::TestBouncer);
    setEntities(base, {before});
    setEntities(cur, {after});
    SnapshotContent back;
    REQUIRE(roundTrip(contentOf(cur), base, back) == DecodeStatus::Complete);
    CHECK(back.state == cur);
}

TEST_CASE(
    "protocol 4: every entity kind to the Sentry (9) round-trips, new in a delta and in full, in at most 192 bits")
{
    // M6 D17: kinds 7-9 need the u4 (a u3 writes the Sentry, 9, as 1). A moving entity with an aux is the dearest.
    const Tick s = 6000;
    QuantizedWorld base = worldAt(s - 20), cur = base;
    cur.tick = s;
    std::vector<QuantizedEntity> list;
    for (uint8_t kind = 1; kind <= static_cast<uint8_t>(EntityKind::Sentry); ++kind) {
        QuantizedEntity e = mover(static_cast<EntityKind>(kind), kind % kMaxKarts, s - kind, kind, kind * 1000);
        e.aux = static_cast<uint16_t>(kind * 7);
        CHECK(detail::fullEntityBits(e) == 192);
        list.push_back(e);
    }
    setEntities(cur, list);
    SnapshotContent back;
    REQUIRE(roundTrip(contentOf(cur), base, back) == DecodeStatus::Complete);
    CHECK(back.state == cur);
    SnapshotParts parts;
    REQUIRE(encodeFullSnapshot(contentOf(cur), parts));
    SnapshotDecoder d;
    DecodeStatus status{};
    for (int p = 0; p < parts.count; ++p) {
        status = d.decode(part(parts, p), back);
    }
    REQUIRE(status == DecodeStatus::Complete);
    CHECK(back.state == cur);
}

TEST_CASE("an occupied seat with nothing held starts its empty run at S + 1, and a seat that is not occupied has none")
{
    const Tick s = 3000;
    QuantizedWorld base = worldAt(s - 10), cur = base;
    cur.tick = s;
    SnapshotContent c = contentOf(cur);
    c.inputs.occupiedSeats = 0x05;
    c.inputs.appliedAtTick[0] = {cmd(1, 2), false};
    c.inputs.appliedAtTick[2] = {cmd(3, 4, kFireHeld), true};
    c.inputs.held[0].firstTick = s + 1;
    c.inputs.held[2].firstTick = s + 1;
    SnapshotContent back;
    REQUIRE(roundTrip(c, base, back) == DecodeStatus::Complete);
    CHECK(sameContent(back, c));
    for (const size_t seat : {size_t{0}, size_t{2}}) {
        CHECK(back.inputs.held[seat].count == 0);
        CHECK(back.inputs.held[seat].firstTick == s + 1); // as SeatInputBuffer::heldAfter gives it
    }
    CHECK(back.inputs.held[1].count == 0);
    CHECK(back.inputs.held[1].firstTick == 0); // a seat nobody holds: left as it was
}
} // TEST_SUITE("net/snapshot")
