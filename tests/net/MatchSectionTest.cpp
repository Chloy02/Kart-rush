// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Protocol 2 (M3 Task 2): the match block on the wire, pinned bit for bit and round-tripped exactly in full and as a
// delta; the two new events, KartWrecked and LootPicked, round-tripped and refused field by field; wireFormEvent, the
// one check the encoder and the server share (B1); validWorld's respawn point; and a protocol-1 Hello turned away.
// Protocol 4 (M6 Task 15, D17) widens the event kind, the wreck's cause and the pickup's weapon to u4.
#include "net/model/BitPacking.hpp"
#include "net/model/SnapshotCodec.hpp"
#include "net/model/Wire.hpp"
#include "sim/Events.hpp"
#include "sim/match/MatchState.hpp"
#include "sim/match/Weapons.hpp"
#include "support/MatchServerTestSupport.hpp"
#include "support/SnapshotTestPackets.hpp"

#include <array>
#include <doctest/doctest.h>
#include <vector>

using namespace kr::net;
using namespace kr::sim;
using namespace kr::test::snapshot;

namespace {

SimEvent wreck(Tick t, uint8_t victim, uint8_t credited, DamageCause cause)
{
    SimEvent e;
    e.tick = t;
    e.kind = EventKind::KartWrecked;
    e.seatA = victim;
    e.seatB = credited;
    e.reserved = static_cast<uint8_t>(cause);
    return e;
}

SimEvent pickup(Tick t, uint8_t seat, uint32_t box, WeaponKind weapon)
{
    SimEvent e;
    e.tick = t;
    e.kind = EventKind::LootPicked;
    e.seatA = seat;
    e.reserved = static_cast<uint8_t>(weapon);
    e.entity = box;
    return e;
}

// A block the sim could hold at `now`: any score and deaths, a spawn 0-7, and each box ready (0), ready again at
// `now`, or later, within the u16 the wire gives it from any tick up to 126 earlier (a baseline that keeps it).
MatchState randomBlock(Gen& g, Tick now)
{
    MatchState m{};
    for (SeatScore& s : m.seats) {
        s = {static_cast<uint8_t>(g.u32()), static_cast<uint8_t>(g.u32()), static_cast<uint8_t>(g.below(8)), 0};
    }
    for (uint32_t& t : m.lootReadyTick) {
        const uint32_t roll = g.below(4);
        t = roll == 0 ? 0 : (roll == 1 ? now : now + g.below(0x10000 - 126));
    }
    return m;
}

// The block as the wire writes it: per seat u8 score, u8 deaths, u3 respawnPoint; per box u1 zero, else u16 ready - S.
void blockBits(Bits& b, const MatchState& m, Tick s)
{
    for (const SeatScore& seat : m.seats) {
        b.u(seat.score, 8).u(seat.deaths, 8).u(seat.respawnPoint, 3);
    }
    for (const uint32_t t : m.lootReadyTick) {
        if (t == 0) {
            b.u(1, 1);
        } else {
            b.u(0, 1).u(t - s, 16);
        }
    }
}

std::vector<uint8_t> written(const QuantizedWorld& cur, const QuantizedWorld* base, size_t& bits)
{
    std::array<uint8_t, 512> buf{};
    detail::BitSink sink(buf);
    detail::writeMatchState(sink, cur, base);
    bits = sink.bitCount();
    return {buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(sink.bytesUsed())};
}

// A full snapshot of c through a fresh decoder, parts in order.
DecodeStatus fullTrip(const SnapshotContent& c, SnapshotContent& back)
{
    SnapshotParts parts;
    REQUIRE(encodeFullSnapshot(c, parts));
    SnapshotDecoder d;
    DecodeStatus status{};
    for (int p = 0; p < parts.count; ++p) {
        status = d.decode(part(parts, p), back);
    }
    return status;
}

} // namespace

TEST_SUITE("net/match-section") {
TEST_CASE("protocol 2: the match block's layout is pinned bit for bit, in full and in a delta")
{
    const Tick s = 5000;
    QuantizedWorld base = worldAt(s - 10), cur = base;
    cur.tick = s;
    for (size_t i = 0; i < kMaxKarts; ++i) {
        cur.match.seats[i] = {static_cast<uint8_t>(250 + i % 6), static_cast<uint8_t>(i), static_cast<uint8_t>(7 - i),
                              0};
    }
    cur.match.lootReadyTick[0] = s;
    cur.match.lootReadyTick[3] = s + 360;
    cur.match.lootReadyTick[15] = s + 0xFFFF;
    CHECK(kProtocolVersion ==
          5); // re-pin, v1.1: Sky Docks and Lava Isle changed shape (M6 D17: 4); the match block is protocol 2's

    Bits full; // RNG, cooldowns, then the block
    full.u64(cur.rngState).u64(cur.rngInc);
    for (int i = 0; i < kPairCooldownCount; ++i) {
        full.u(0, 4);
    }
    blockBits(full, cur.match, s);
    size_t bits = 0;
    CHECK(written(cur, nullptr, bits) == full.bytes());
    CHECK(bits == full.n);
    CHECK(bits == 128 + 112 + 8 * 19 + 13 * 1 + 3 * 17);

    Bits delta; // RNG and cooldowns unchanged, the block changed
    delta.u(0, 1).u(0, 1).u(1, 1);
    blockBits(delta, cur.match, s);
    CHECK(written(cur, &base, bits) == delta.bytes());
    CHECK(bits == delta.n);

    // Decoding the pinned bits gives the block back.
    for (const bool asDelta : {false, true}) {
        const auto bytes = asDelta ? delta.bytes() : full.bytes();
        BitReader r(bytes);
        QuantizedWorld out = base;
        out.tick = s;
        REQUIRE(detail::readMatchState(r, asDelta ? &base : nullptr, out));
        CHECK(out.match == cur.match);
        CHECK(out.rngState == cur.rngState);
    }
}

TEST_CASE("an unchanged block costs exactly 1 bit in a delta, and a changed one 1 bit and the block")
{
    const Tick s = 9000;
    QuantizedWorld base = worldAt(s - 12);
    base.match.seats[2] = {4, 1, 6, 0};
    base.match.lootReadyTick[5] = s + 100;
    QuantizedWorld cur = base;
    cur.tick = s;
    size_t unchanged = 0, zero = 0, changed = 0;
    static_cast<void>(written(cur, &base, unchanged));
    QuantizedWorld zeroBase = worldAt(s - 12), zeroCur = zeroBase;
    zeroCur.tick = s;
    static_cast<void>(written(zeroCur, &zeroBase, zero));
    CHECK(unchanged == 3); // RNG, cooldowns and the block: one "unchanged" bit each
    CHECK(zero == 3);
    cur.match.seats[2].score = 5;
    static_cast<void>(written(cur, &base, changed));
    CHECK(changed == 3 + 8 * 19 + 15 * 1 + 17);
    CHECK(deltaBits(contentOf(cur), base, 0) == deltaBits(contentOf(zeroCur), zeroBase, 0) + 8 * 19 + 15 + 17);
}

TEST_CASE("every match block value round-trips exactly, in full and as a delta")
{
    const Tick s = 20000;
    QuantizedWorld base = worldAt(s - 10);
    base.match.lootReadyTick[1] = s - 4; // pending in the baseline, ready (0) at S
    QuantizedWorld cur = base;
    cur.tick = s;
    cur.match.seats[0] = {255, 255, 7, 0};
    cur.match.seats[7] = {1, 0, 0, 0};
    cur.match.lootReadyTick = {};
    cur.match.lootReadyTick[0] = s;           // ready again at S itself: non-zero, offset 0
    cur.match.lootReadyTick[2] = s + 360;     // the loot respawn
    cur.match.lootReadyTick[15] = s + 0xFFFF; // the furthest a u16 holds
    SnapshotContent back;
    REQUIRE(roundTrip(contentOf(cur), base, back) == DecodeStatus::Complete);
    CHECK(back.state == cur);
    REQUIRE(fullTrip(contentOf(cur), back) == DecodeStatus::Complete);
    CHECK(back.state == cur);

    Gen g(0x3A7C);
    for (int i = 0; i < 300; ++i) {
        CAPTURE(i);
        const Tick baseTick = 1000 + 2 * g.below(100000), curTick = baseTick + 2 * (1 + g.below(63));
        const bool kept = g.chance(30); // a block the baseline already had: no box in it is ready before S
        QuantizedWorld b = randomWorld(g, baseTick, 8);
        b.match = randomBlock(g, kept ? curTick : baseTick);
        QuantizedWorld c = evolveWorld(g, b, curTick);
        c.match = kept ? b.match : randomBlock(g, curTick);
        const SnapshotContent content = contentOf(c);
        SnapshotDecoder d;
        prime(d, contentOf(b));
        const Delta enc = encodeDelta(content, b);
        if (enc.result.fits) {
            REQUIRE(d.decode(enc.packet(), back) == DecodeStatus::Complete);
            CHECK(back.state == c);
        }
        REQUIRE(fullTrip(content, back) == DecodeStatus::Complete);
        CHECK(back.state == c);
    }
}

TEST_CASE("a ready tick past the largest tick is refused")
{
    const Tick s = 0xFFFFFF00u;
    for (const uint32_t offset : {0xFFu, 0x100u}) { // S + 0xFF is the largest tick; one more wraps
        Bits b;
        b.u64(1).u64(1);
        for (int i = 0; i < kPairCooldownCount; ++i) {
            b.u(0, 4);
        }
        for (int seat = 0; seat < kMaxKarts; ++seat) {
            b.u(0, 8).u(0, 8).u(0, 3);
        }
        for (int box = 0; box < kMaxLootBoxes; ++box) {
            if (box == 4) {
                b.u(0, 1).u(offset, 16);
            } else {
                b.u(1, 1);
            }
        }
        const auto bytes = b.bytes();
        BitReader r(bytes);
        QuantizedWorld out;
        out.tick = s;
        CAPTURE(offset);
        CHECK(detail::readMatchState(r, nullptr, out) == (offset == 0xFFu));
    }
}

TEST_CASE("validWorld refuses a respawn point of 8 or more")
{
    QuantizedWorld w = worldAt(100);
    CHECK(detail::validWorld(w));
    w.match.seats[3].respawnPoint = 7;
    CHECK(detail::validWorld(w));
    w.match.seats[3].respawnPoint = 8;
    CHECK_FALSE(detail::validWorld(w));
    w.match.seats[3].respawnPoint = 255;
    CHECK_FALSE(detail::validWorld(w));
}

TEST_CASE("KartWrecked and LootPicked round-trip, as a delta and in full, at 25 bits each")
{
    // Re-pin, M6 D17: 25 bits, was 23 (the kind and the cause or weapon are u4), and every cause 1-9 and weapon 1-8.
    const Tick s = 3000;
    QuantizedWorld base = worldAt(s - 10), cur = base;
    cur.tick = s;
    std::vector<SimEvent> events;
    for (uint8_t cause = 1; cause <= 9; ++cause) {
        events.push_back(wreck(s - cause, cause % 8, cause == 5 ? kNoSeat : static_cast<uint8_t>((cause + 3) % 8),
                               static_cast<DamageCause>(cause)));
    }
    events.push_back(wreck(s - 1023, 7, 0, DamageCause::Ram));
    events.push_back(wreck(s, 0, kNoSeat, DamageCause::Void));
    for (uint8_t w = 1; w <= 8; ++w) {
        events.push_back(
            pickup(s - w, static_cast<uint8_t>((w * 2 - 1) % 8), w == 8 ? 15u : w, static_cast<WeaponKind>(w)));
    }
    events.push_back(pickup(s, 0, 0, WeaponKind::Stinger));
    for (const SimEvent& e : events) {
        CHECK(detail::eventBits(e) == 25); // u4 kind · u10 age · u3 · u4 · u4
        CHECK(wireFormEvent(e));
    }
    SnapshotContent c = contentOf(cur);
    setEvents(c, events);
    SnapshotContent back;
    REQUIRE(roundTrip(c, base, back) == DecodeStatus::Complete);
    CHECK(sameContent(back, c));
    REQUIRE(fullTrip(c, back) == DecodeStatus::Complete);
    CHECK(sameContent(back, c));
    CHECK(back.events[4].seatB == kNoSeat);
    CHECK(back.events[8].reserved == static_cast<uint8_t>(DamageCause::Shatter)); // the new maxima: cause 9
    CHECK(back.events[11].entity == 1);
    CHECK(back.events[11].seatB == kNoSeat);
    CHECK(back.events[18].reserved == static_cast<uint8_t>(WeaponKind::Sentry)); // and weapon 8
    CHECK(back.events[18].entity == 15);
}

TEST_CASE("the decoder refuses a KartWrecked or LootPicked field the wire cannot mean")
{
    const Tick s = 400;
    const uint32_t age = 10;
    const QuantizedWorld empty = worldAt(s - age);
    const auto decodeOne = [&](uint32_t kind, uint32_t a, uint32_t b, uint32_t c, SnapshotContent& out) {
        Bits bits;
        rawDelta(
            bits, s, age, noInputs, [&](Bits& e) { e.u(1, 6).u(kind, 4).u(2, 10).u(a, 3).u(b, 4).u(c, 4); },
            noEntities);
        SnapshotDecoder d;
        prime(d, contentOf(empty));
        return d.decode(bits.bytes(), out);
    };
    SnapshotContent out;
    for (uint32_t seatB = 0; seatB < 16; ++seatB) { // 0-7 a seat, 8 none, 9-15 nothing
        CAPTURE(seatB);
        REQUIRE(decodeOne(6, 3, seatB, 2, out) == (seatB <= 8 ? DecodeStatus::Complete : DecodeStatus::Malformed));
        if (seatB <= 8) {
            CHECK(out.events[0] ==
                  wreck(s - 2, 3, seatB == 8 ? kNoSeat : static_cast<uint8_t>(seatB), DamageCause::Rocket));
        }
    }
    for (uint32_t cause = 0; cause < 16; ++cause) { // re-pin, M6 D17: DamageCause is 1-9, in a u4 (0-15)
        CAPTURE(cause);
        CHECK(decodeOne(6, 1, 8, cause, out) ==
              (cause >= 1 && cause <= 9 ? DecodeStatus::Complete : DecodeStatus::Malformed));
    }
    for (uint32_t weapon = 0; weapon < 16; ++weapon) { // re-pin, M6 D17: WeaponKind is 1-8, in a u4 (0-15)
        CAPTURE(weapon);
        CHECK(decodeOne(7, 2, 9, weapon, out) ==
              (weapon >= 1 && weapon < kr::sim::kWeaponKinds ? DecodeStatus::Complete : DecodeStatus::Malformed));
    }
    for (const uint32_t kind : {0u, 8u, 15u}) { // M6 D17: EventKind is 1-7, in a u4; 8-15 name no event
        CAPTURE(kind);
        CHECK(decodeOne(kind, 1, 8, 1, out) == DecodeStatus::Malformed);
    }
    for (uint32_t box = 0; box < 16; ++box) { // every u4 is a box
        REQUIRE(decodeOne(7, 6, box, 3, out) == DecodeStatus::Complete);
        CHECK(out.events[0] == pickup(s - 2, 6, box, WeaponKind::PocketMines));
    }
}

TEST_CASE("wireFormEvent: every kind's own fields, the new kinds' use of reserved included")
{
    const Tick t = 500;
    // M1's kinds, as before: reserved is always 0.
    SimEvent bump = bumpEvent(t, 1, 2);
    CHECK(wireFormEvent(bump));
    const uint32_t id = makeEntityId(3, 480, 2).value;
    for (const EventKind k : {EventKind::EntitySpawned, EventKind::EntityDespawned, EventKind::EntityEvicted}) {
        SimEvent e = entityEvent(k, t, id);
        CHECK(wireFormEvent(e));
        e.seatA = 4;
        CHECK_FALSE(wireFormEvent(e));
        e = entityEvent(k, t, id);
        e.seatB = 0;
        CHECK_FALSE(wireFormEvent(e));
        e = entityEvent(k, t, id);
        e.reserved = 1;
        CHECK_FALSE(wireFormEvent(e));
    }
    SimEvent hit = entityEvent(EventKind::EntityHitKart, t, id, 6);
    CHECK(wireFormEvent(hit));
    hit.reserved = 2;
    CHECK_FALSE(wireFormEvent(hit));
    bump.reserved = 1;
    CHECK_FALSE(wireFormEvent(bump));
    bump = bumpEvent(t, 1, 8);
    CHECK_FALSE(wireFormEvent(bump));
    SimEvent none = bumpEvent(t, 1, 2);
    none.kind = static_cast<EventKind>(0);
    CHECK_FALSE(wireFormEvent(none));

    // KartWrecked: seatA a seat, seatB a seat or none, reserved a DamageCause, no entity.
    for (uint8_t seatB = 0; seatB < kMaxKarts; ++seatB) {
        CHECK(wireFormEvent(wreck(t, 0, seatB, DamageCause::Mine)));
    }
    CHECK(wireFormEvent(wreck(t, 7, kNoSeat, DamageCause::Void)));
    CHECK_FALSE(wireFormEvent(wreck(t, 8, 1, DamageCause::Mine)));
    CHECK_FALSE(wireFormEvent(wreck(t, kNoSeat, 1, DamageCause::Mine)));
    for (const uint8_t seatB : {uint8_t{8}, uint8_t{9}, uint8_t{15}, uint8_t{16}, uint8_t{0xFE}}) {
        CHECK_FALSE(wireFormEvent(wreck(t, 0, seatB, DamageCause::Mine)));
    }
    for (uint8_t cause = 1; cause <= 9; ++cause) { // re-pin, M6 D17: causes 6-9 travel since protocol 4
        CHECK(wireFormEvent(wreck(t, 0, 1, static_cast<DamageCause>(cause))));
    }
    for (const uint8_t cause : {uint8_t{0}, uint8_t{10}, uint8_t{15}, uint8_t{255}}) {
        CHECK_FALSE(wireFormEvent(wreck(t, 0, 1, static_cast<DamageCause>(cause))));
    }
    SimEvent withEntity = wreck(t, 0, 1, DamageCause::Rocket);
    withEntity.entity = id;
    CHECK_FALSE(wireFormEvent(withEntity));

    // LootPicked: seatA a seat, no seatB, reserved a WeaponKind, entity a box index.
    for (uint32_t box = 0; box < kMaxLootBoxes; ++box) {
        CHECK(wireFormEvent(pickup(t, 3, box, WeaponKind::SpikeRing)));
    }
    CHECK_FALSE(wireFormEvent(pickup(t, 3, 16, WeaponKind::SpikeRing)));
    CHECK_FALSE(wireFormEvent(pickup(t, 3, id, WeaponKind::SpikeRing)));
    CHECK_FALSE(wireFormEvent(pickup(t, 8, 1, WeaponKind::Stinger)));
    CHECK_FALSE(wireFormEvent(pickup(t, 3, 1, WeaponKind::None)));
    CHECK(wireFormEvent(pickup(t, 3, 1, WeaponKind::Sentry)));
    // Re-pin, M6 D17: 9 fits the u4 now, so wireFormEvent alone refuses it, as past WeaponKind's table (1-8).
    CHECK_FALSE(wireFormEvent(pickup(t, 3, 1, static_cast<WeaponKind>(9))));
    CHECK_FALSE(wireFormEvent(pickup(t, 3, 1, static_cast<WeaponKind>(15))));
    SimEvent withSeatB = pickup(t, 3, 1, WeaponKind::Stinger);
    withSeatB.seatB = 2;
    CHECK_FALSE(wireFormEvent(withSeatB));
}

TEST_CASE("a protocol-1 Hello gets VersionMismatch, and takes no seat")
{
    kr::test::server::Rig rig(1);
    kr::test::server::FakeClient& old = rig.add();
    old.hello(1);
    rig.pump();
    CHECK_FALSE(old.welcome.has_value());
    CHECK(old.reject == RejectReason::VersionMismatch);
    CHECK_FALSE(rig.server->started());
}

TEST_CASE("the server's match block reaches its client exactly, through the full snapshot and the deltas")
{
    kr::test::server::Rig rig(1);
    kr::test::server::FakeClient& c = rig.join();
    c.autoAck = true;
    REQUIRE(rig.server->started());
    MatchState block{};
    block.seats[0] = {3, 1, 5, 0};
    block.lootReadyTick[2] = rig.server->tick() + 600; // past every snapshot this case takes
    kr::test::server::liveState(*rig.server).match = block;
    rig.runToTick(rig.server->tick() + 40);
    REQUIRE_FALSE(c.snaps.empty());
    CHECK(c.snaps.back().content.state.match == block);

    block.seats[6] = {9, 2, 1, 0};
    block.lootReadyTick[11] = rig.server->tick() + 360;
    kr::test::server::liveState(*rig.server).match = block;
    rig.runToTick(rig.server->tick() + 40);
    CHECK_FALSE(c.snaps.back().full); // a delta carried the change
    CHECK(c.snaps.back().content.state.match == block);
}
} // TEST_SUITE("net/match-section")
