// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The snapshot codec's packet limit, by mechanism (Task 14, ADR-004 as revised): the synthetic worst case fits one
// packet, the fire-spam steady state in two variants, events that do not fit are deferred in order whatever the bit
// alignment, an oversize world falls back to full parts, and a full snapshot at the entity cap comes in two or three
// parts.
#include "net/model/InputPipeline.hpp"
#include "net/model/SnapshotCodec.hpp"
#include "support/SnapshotTestPackets.hpp"

#include <algorithm>
#include <array>
#include <doctest/doctest.h>
#include <vector>

using namespace kr::net;
using namespace kr::sim;
using namespace kr::test::snapshot;

namespace {

// The kinds of a held run's commands, which fix its bits: the first is 0 (19 bits) or 1 (27, a release); each next is 0
// (the same as the one before: 1 bit), 1 (another: 20 bits) or 2 (another with a release: 28). Depth first, at most 12
// commands, `bits` in all.
bool pickKinds(size_t bits, std::vector<int>& kinds)
{
    constexpr std::array<size_t, 3> next{1, 20, 28};
    const size_t count = kinds.size();
    for (int kind = 0; kind < (count == 0 ? 2 : 3) && count < 12; ++kind) {
        const size_t cost = count == 0 ? (kind == 0 ? 19 : 27) : next[static_cast<size_t>(kind)];
        if (cost > bits) {
            continue;
        }
        kinds.push_back(kind);
        if (cost == bits || pickKinds(bits - cost, kinds)) {
            return true;
        }
        kinds.pop_back();
    }
    return false;
}

InputRun runOfKinds(const std::vector<int>& kinds, Tick first)
{
    InputRun run;
    run.firstTick = first;
    run.count = static_cast<int>(kinds.size());
    for (size_t i = 0; i < kinds.size(); ++i) {
        const auto step = static_cast<int>(i) * 5;
        run.cmds[i] = i == 0
                          ? (kinds[0] == 0 ? cmd(1, 50) : cmd(1, 50, kFireReleased, 9))
                          : (kinds[i] == 0 ? run.cmds[i - 1]
                                           : (kinds[i] == 1 ? cmd(step + 2, 50) : cmd(step + 3, 50, kFireReleased, 7)));
    }
    return run;
}

// The fire-spam delta with no events and exactly `target` bits: seats 0 to 6 hold up to 12 inputs, shortened one
// command at a time until seat 7's run (6 bits and at least a command) can make up the rest, and then seat 7's commands
// are picked to land on the bit.
bool fitDeltaBits(FireSpam& f, size_t target)
{
    std::array<int, kMaxKarts> held{12, 12, 12, 12, 12, 12, 12, 0};
    for (int seat = 6;; held[static_cast<size_t>(seat)]--) {
        f = fireSpam(held, 0);
        if (deltaBits(f.content, f.base, 0) + 6 + 19 <= target) {
            break;
        }
        while (seat >= 0 && held[static_cast<size_t>(seat)] == 0) {
            --seat;
        }
        if (seat < 0) {
            return false;
        }
    }
    std::vector<int> kinds;
    if (!pickKinds(target - deltaBits(f.content, f.base, 0) - 6, kinds)) {
        return false;
    }
    f.content.inputs.held[7] = runOfKinds(kinds, f.cur.tick + 1);
    return deltaBits(f.content, f.base, 0) == target;
}

// The ruling's worst case (B1, m4): 8 karts changed in every group, 64 entities (moved, at rest and 8 new), 7 bot
// seats holding 12 inputs, and 32 hits due. Its match block is zero in both, so in a delta it is one bit.
struct WorstCase {
    QuantizedWorld base;
    SnapshotContent c;
};

WorstCase worstCase()
{
    const Tick baseTick = 19988, s = baseTick + 12; // a 150 ms baseline is 10-12 ticks old
    QuantizedWorld base = worldAt(baseTick), cur = base;
    cur.tick = s;
    cur.rngState += 1;
    for (uint8_t& c : cur.pairCooldown) {
        c = 5;
    }
    for (size_t i = 0; i < kMaxKarts; ++i) {
        base.karts[i] = kartAt(static_cast<int32_t>(i) * 1000, 40, -static_cast<int32_t>(i) * 900);
        cur.karts[i] = changedKart(base.karts[i]);
    }
    std::vector<QuantizedEntity> was, now;
    for (uint8_t i = 0; i < 12; ++i) { // 12 bouncers with new velocities, 12 rockets whose velocity stands
        QuantizedEntity b = mover(EntityKind::TestBouncer, i % 8, 19000, i, 100 + i),
                        r = mover(EntityKind::TestRocket, i % 8, 19900, i, 200 + i);
        was.push_back(b), was.push_back(r);
        QuantizedEntity b2 = moved(later(b, 12)), r2 = moved(later(r, 12));
        b2.velocity = {-777, 55, 1234};
        now.push_back(b2), now.push_back(r2);
    }
    for (uint8_t i = 0; i < 24; ++i) {
        QuantizedEntity m = makeEntity(EntityKind::TestMine, i % 8, 18000, i);
        m.position = {i * 1000, 0, 0};
        was.push_back(m), now.push_back(later(m, 12));
    }
    for (uint8_t i = 0; i < 8; ++i) {
        QuantizedEntity t = makeEntity(EntityKind::TestTurret, i, 18100, 50);
        t.position = {0, i * 1000, 0};
        was.push_back(t), now.push_back(later(t, 12));
        now.push_back(mover(EntityKind::TestRocket, i, s - 3, 7, 300 + i)); // 8 new rockets
    }
    setEntities(base, was);
    setEntities(cur, now);

    SnapshotContent c = contentOf(cur);
    fillInputs(c, {3, 12, 12, 12, 12, 12, 12, 12}); // one client seat with 3 held, 7 bot seats with 12
    std::vector<SimEvent> events;
    for (uint8_t i = 0; i < 32; ++i) {
        events.push_back(entityEvent(EventKind::EntityHitKart, s - (i % 4), cur.entities[i].id, i % 8));
    }
    setEvents(c, events);
    return {base, c};
}

// The worst case's relay, on the odd tick after S: 7 seats of 4 commands, every one unlike the one before.
size_t worstRelaySize(Tick s)
{
    InputRelayMsg relay;
    relay.serverTick = s + 1;
    for (uint8_t seat = 1; seat < kMaxKarts; ++seat) {
        RelayRun& run = relay.runs[relay.runCount++];
        run.seat = seat;
        run.inputs = churn(s + 1, 4, seat);
        for (int i = 1; i < 4; i += 2) { // every command with a release, each unlike the one before
            run.inputs.cmds[static_cast<size_t>(i)] = cmd(i + seat, 60, kFireReleased, static_cast<uint8_t>(30 + i));
        }
    }
    std::array<uint8_t, 256> relayBytes{};
    return encode(relay, relayBytes);
}

} // namespace

TEST_SUITE("net/snapshot") {
// ---- the packet limit ----

TEST_CASE("the ruling's worst case fits one packet")
{
    const auto [base, c] = worstCase();
    const Tick s = c.header.tick;

    const Delta d = encodeDelta(c, base);
    // The pinned parts of the estimate (B1, m4): 79 + 2,396 + 1,382 + 243 + 2,840 + 3,833 = 10,773 bits. Re-pin,
    // protocol 2: the match section's 242 bits gain the match block's "unchanged" bit. Re-pin, protocol 4 (M6 D17):
    // the 32 hits' u4 kinds make the events 1,414 and the 8 new rockets' make the entities 3,841: 10,813 bits.
    CHECK(deltaBits(c, base, 32) == 10813);
    CHECK(d.result.fits);
    CHECK(d.result.eventsWritten == 32);
    CHECK(d.result.size == 1352);
    CHECK(d.result.size <= kMaxPacketPayload);

    const size_t relaySize = worstRelaySize(s);
    CHECK(relaySize == 112);
    const size_t perSecond = (d.result.size + 40) * 30 + (relaySize + 40) * 30;
    CHECK(perSecond <= 48000); // 384 kbps
    MESSAGE("worst case: " << d.result.size << " B, " << d.result.eventsWritten << " events, relay " << relaySize
                           << " B, " << perSecond * 8 / 1000 << " kbps (" << perSecond << " B/s of 48,000)");
    SnapshotContent back;
    REQUIRE(roundTrip(c, base, back) == DecodeStatus::Complete);
    CHECK(sameContent(back, c));
}

TEST_CASE("protocol 2: the worst case with a changed match block defers events, and holds 384 kbps")
{
    // Review minor 2: every seat's score, deaths and spawn changed, and all 16 boxes waiting, the dearest block (1 +
    // 8 x 19 + 16 x 17 = 425 bits). With all 32 hits that is 1,405 B (1,400 before protocol 4's u4 kinds), past the
    // limit, so events are deferred: the designed mechanism (ADR-004, revised), never state.
    auto [base, c] = worstCase();
    const Tick s = c.header.tick;
    for (size_t i = 0; i < kMaxKarts; ++i) {
        c.state.match.seats[i] = {static_cast<uint8_t>(20 + i), static_cast<uint8_t>(i), static_cast<uint8_t>(i), 0};
    }
    for (size_t box = 0; box < kMaxLootBoxes; ++box) {
        c.state.match.lootReadyTick[box] = s + 360 - static_cast<Tick>(box);
    }
    const size_t allEvents = deltaBits(c, base, 32);
    CHECK(allEvents == 10813 - 1 + 425); // re-pin, protocol 4: the worst case above
    CHECK((allEvents + 7) / 8 == 1405);
    const Delta d = encodeDelta(c, base);
    REQUIRE(d.result.fits);
    CHECK(d.result.eventsWritten == 23); // re-pin, protocol 4: the 9,829 bits without events leave 1,051: 23 hits of 44
    CHECK(d.result.size == 1356);
    const size_t perSecond = (d.result.size + 40) * 30 + (worstRelaySize(s) + 40) * 30;
    CHECK(perSecond <= 48000); // 384 kbps
    MESSAGE("worst case with a changed match block: " << (allEvents + 7) / 8 << " B with all 32 events; sent "
                                                      << d.result.size << " B with " << d.result.eventsWritten
                                                      << " events, " << perSecond * 8 / 1000 << " kbps (" << perSecond
                                                      << " B/s of 48,000)");
    SnapshotContent back;
    REQUIRE(roundTrip(c, base, back) == DecodeStatus::Complete);
    SnapshotContent expected = c;
    expected.eventCount = d.result.eventsWritten;
    CHECK(sameContent(back, expected));
}

TEST_CASE("fire-spam steady state: 8 clients")
{
    const FireSpam f = fireSpam({2, 2, 2, 2, 2, 2, 2, 2}, 16);
    const Delta d = encodeDelta(f.content, f.base);
    checkPacketLimit(f, d);
    CHECK(d.result.eventsWritten == 16);
    const size_t rate = ((d.result.size + 40) + (56 + 40)) * 30 * 8;
    MESSAGE("fire-spam, 8 clients: " << d.result.size << " B with " << d.result.eventsWritten << " events; "
                                     << rate / 1000 << " kbps with a 56 B relay (a stress figure, not a gate)");
    CHECK(d.result.size >= 1100);
    CHECK(d.result.size <= 1360);
}

TEST_CASE("fire-spam steady state: 4 clients and 4 server seats, with 32 events due")
{
    const FireSpam f = fireSpam({2, 2, 2, 2, 12, 12, 12, 12}, 32);
    const Delta d = encodeDelta(f.content, f.base);
    checkPacketLimit(f, d);
    FireSpam none = f;
    none.content.eventCount = 0;
    const Delta zero = encodeDelta(none.content, none.base);
    CHECK(d.result.eventsWritten > 0);
    CHECK(d.result.eventsWritten < 32); // forced by construction: the zero-event delta leaves room for 9-18 events
    MESSAGE("fire-spam, 4 + 4: " << zero.result.size << " B with no events, " << d.result.size << " B with "
                                 << d.result.eventsWritten << " of 32 events");
}

TEST_CASE("events that don't fit are deferred, whatever the bit alignment, and the world state is complete")
{
    for (int held = 0; held <= 12; ++held) { // each step shifts what is left for events by whole commands
        CAPTURE(held);
        FireSpam f = fireSpam({held, 12, 12, 12, 12, 12, 2, 2}, 32);
        std::vector<SimEvent> mixed; // the sizes differ (19, 40 and 43 bits), so a skipped big one would show
        for (int i = 0; i < 32; ++i) {
            mixed.push_back(i % 2 == 0 ? bumpEvent(f.cur.tick - 1, 1, 2)
                                       : entityEvent(EventKind::EntityHitKart, f.cur.tick, f.cur.entities[0].id, 3));
        }
        setEvents(f.content, mixed);
        const Delta d = encodeDelta(f.content, f.base);
        if (!d.result.fits) {
            continue;
        }
        checkPacketLimit(f, d);
        if (held == 6) {
            FireSpam none = f;
            none.content.eventCount = 0;
            const size_t zero = encodeDelta(none.content, none.base).result.size;
            CHECK(zero >= 1250);
            CHECK(zero <= 1350);
            CHECK(d.result.eventsWritten < 32);
            MESSAGE("deferral: " << zero << " B with no events; " << d.result.eventsWritten << " of 32 events written, "
                                 << d.result.size << " B");
        }
    }

    // Exact fits: events that fill the packet to its last bit are all written, and one more is deferred.
    int exact = 0, deferred = 0;
    for (int held0 = 0; held0 <= 12; ++held0) {
        for (const int held1 : {0, 4, 9}) {
            CAPTURE(held0);
            CAPTURE(held1);
            FireSpam f = fireSpam({held0, held1, 12, 12, 12, 12, 2, 2}, 0);
            const size_t zeroBits = deltaBits(f.content, f.base, 0);
            std::vector<SimEvent> fill = zeroBits < kLimitBits
                                             ? eventsOfBits(kLimitBits - zeroBits, f.cur.tick, f.cur.entities[0].id, 31)
                                             : std::vector<SimEvent>{};
            if (fill.empty()) {
                continue;
            }
            const size_t exactCount = fill.size();
            const size_t exactBits = kLimitBits - zeroBits;
            fill.push_back(bumpEvent(f.cur.tick - 1, 1, 2));
            setEvents(f.content, fill);
            const Delta d = encodeDelta(f.content, f.base);
            checkPacketLimit(f, d);
            CHECK(d.result.eventsWritten == static_cast<int>(exactCount));
            CHECK(d.result.size == kMaxPacketPayload);
            ++exact;

            // And with 20 bits to spare: a hit (43 bits) does not fit, so it is deferred, and the bump after it (19
            // bits, which would fit) is deferred behind it, because events go out in order.
            if (exactBits < 20) {
                continue;
            }
            std::vector<SimEvent> spare;
            if (exactBits > 20) {
                spare = eventsOfBits(exactBits - 20, f.cur.tick, f.cur.entities[0].id, 30);
                if (spare.empty()) {
                    continue;
                }
            }
            const size_t spareCount = spare.size();
            spare.push_back(entityEvent(EventKind::EntityHitKart, f.cur.tick, f.cur.entities[0].id, 3));
            spare.push_back(bumpEvent(f.cur.tick - 1, 1, 2));
            setEvents(f.content, spare);
            const Delta e = encodeDelta(f.content, f.base);
            checkPacketLimit(f, e);
            CHECK(e.result.eventsWritten == static_cast<int>(spareCount));
            ++deferred;
        }
    }
    CHECK(deferred >= 3);
    CHECK(exact >= 3);
    MESSAGE(exact << " of 39 input mixes left room that events fill exactly, " << deferred << " an in-order deferral");
}

TEST_CASE("an out buffer smaller than the limit sets the limit")
{
    const FireSpam f = fireSpam({2, 2, 2, 2, 12, 12, 12, 12}, 32);
    std::array<uint8_t, 1000> small{};
    const DeltaEncodeResult r = encodeDeltaSnapshot(f.content, f.base, small);
    CHECK_FALSE(r.fits); // the delta with no events is about 1,270 B
    CHECK(r.size == 0);
    std::array<uint8_t, 2000> large{};
    const DeltaEncodeResult big = encodeDeltaSnapshot(f.content, f.base, large);
    CHECK(big.fits); // the limit is 1,360 B however much room there is
    CHECK(big.size <= kMaxPacketPayload);
}

TEST_CASE("an oversize world falls back to full parts")
{
    QuantizedWorld base = worldAt(7000), cur = base;
    cur.tick = 7010;
    std::vector<QuantizedEntity> now;
    for (uint8_t i = 0; i < 64; ++i) {
        now.push_back(mover(EntityKind::TestRocket, i % 8, 7005, i, 100 * i));
    }
    for (size_t i = 0; i < kMaxKarts; ++i) {
        base.karts[i] = kartAt(static_cast<int32_t>(i) * 1000, 0, 0);
        cur.karts[i] = changedKart(base.karts[i]);
    }
    setEntities(cur, now);
    SnapshotContent c = contentOf(cur);
    fillInputs(c, {2, 2, 2, 2, 2, 2, 2, 2});
    setEvents(c, {bumpEvent(7009, 1, 2)});

    const Delta d = encodeDelta(c, base);
    CHECK_FALSE(d.result.fits);
    CHECK(d.result.size == 0);
    CHECK(d.result.eventsWritten == 0);
    CHECK(deltaBits(c, base, 0) > kLimitBits);

    SnapshotParts parts;
    REQUIRE(encodeFullSnapshot(c, parts));
    CHECK(parts.count >= 2);
    CHECK(parts.count <= kMaxSnapshotParts);
    for (int p = 0; p < parts.count; ++p) {
        CHECK(parts.sizes[static_cast<size_t>(p)] <= kMaxPacketPayload);
    }
    SnapshotDecoder dec;
    SnapshotContent back;
    DecodeStatus status{};
    for (int p = 0; p < parts.count; ++p) {
        status = dec.decode(part(parts, p), back);
    }
    CHECK(status == DecodeStatus::Complete);
    CHECK(back.state == cur);
    MESSAGE("oversize: delta needs " << (deltaBits(c, base, 0) + 7) / 8 << " B with no events; full snapshot in "
                                     << parts.count << " parts");
}

TEST_CASE("a full snapshot at the entity cap is complete, in at most three parts")
{
    const SnapshotContent c = atTheCap(false);
    SnapshotParts parts;
    REQUIRE(encodeFullSnapshot(c, parts));
    REQUIRE(parts.count <= kMaxSnapshotParts);
    size_t total = 0;
    for (int p = 0; p < parts.count; ++p) {
        CHECK(parts.sizes[static_cast<size_t>(p)] <= kMaxPacketPayload);
        total += parts.sizes[static_cast<size_t>(p)];
    }
    CHECK(parts.count == 2); // with the cap's usual mix: 32 projectiles, 24 mines and 8 turrets
    SnapshotDecoder d;
    SnapshotContent back;
    DecodeStatus status{};
    for (int p = 0; p < parts.count; ++p) {
        status = d.decode(part(parts, p), back);
    }
    REQUIRE(status == DecodeStatus::Complete);
    CHECK(back.state == c.state);
    CHECK(back.eventCount == parts.eventsWritten);
    CHECK(std::equal(back.events.begin(), back.events.begin() + back.eventCount, c.events.begin()));
    CHECK(parts.eventsWritten == 32); // part 0 has room for all of them, so none is deferred
    CHECK(parts.sizes[0] >= 996);     // re-pin, protocol 2: 975-995 plus the match block in full, 168 bits (21 B)
    CHECK(parts.sizes[0] <= 1016);
    CHECK(parts.sizes[1] >= 1205);
    CHECK(parts.sizes[1] <= 1230);
    MESSAGE("full snapshot at the cap: part 0 " << parts.sizes[0] << " B (" << parts.eventsWritten
                                                << " events), entities " << parts.sizes[1] << " B, total " << total
                                                << " B in " << parts.count << " parts");
}

TEST_CASE("entities that fill part 1 go on in part 2, and three parts assemble in any order")
{
    const SnapshotContent c = atTheCap(true);
    SnapshotParts parts;
    REQUIRE(encodeFullSnapshot(c, parts));
    REQUIRE(parts.count == 3); // 64 x 191 bits is more than one part
    for (int p = 0; p < 3; ++p) {
        CHECK(parts.sizes[static_cast<size_t>(p)] <= kMaxPacketPayload);
    }
    CHECK(parts.sizes[1] > kMaxPacketPayload - 24); // part 1 took as many as would fit
    std::array<int, 3> order{0, 1, 2};
    int permutations = 0;
    do {
        SnapshotDecoder d;
        SnapshotContent back;
        for (int i = 0; i < 3; ++i) {
            const DecodeStatus st = d.decode(part(parts, order[static_cast<size_t>(i)]), back);
            CHECK(st == (i == 2 ? DecodeStatus::Complete : DecodeStatus::NeedOtherPart));
        }
        CHECK(back.state == c.state);
        ++permutations;
    } while (std::next_permutation(order.begin(), order.end()));
    CHECK(permutations == 6);

    // A part that arrives twice, by a duplicated packet, changes nothing and is not an error.
    SnapshotDecoder d;
    SnapshotContent back;
    CHECK(d.decode(part(parts, 1), back) == DecodeStatus::NeedOtherPart);
    CHECK(d.decode(part(parts, 1), back) == DecodeStatus::NeedOtherPart);
    CHECK(d.decode(part(parts, 0), back) == DecodeStatus::NeedOtherPart);
    CHECK(d.decode(part(parts, 0), back) == DecodeStatus::NeedOtherPart);
    CHECK(d.decode(part(parts, 2), back) == DecodeStatus::Complete);
    CHECK(back.state == c.state);
}

TEST_CASE("a zero-event delta of exactly 1,360 B fits, and one bit more falls back to full parts")
{
    FireSpam f = fireSpam({2, 2, 2, 2, 2, 2, 2, 2}, 0);
    REQUIRE(fitDeltaBits(f, kLimitBits));
    setEvents(f.content, {bumpEvent(f.cur.tick - 1, 1, 2)}); // due, with no room left for it
    const Delta d = encodeDelta(f.content, f.base);
    checkPacketLimit(f, d);
    CHECK(d.result.size == kMaxPacketPayload);
    CHECK(d.result.eventsWritten == 0);

    FireSpam over = fireSpam({2, 2, 2, 2, 2, 2, 2, 2}, 0);
    REQUIRE(fitDeltaBits(over, kLimitBits + 1));
    const Delta dOver = encodeDelta(over.content, over.base);
    CHECK_FALSE(dOver.result.fits);
    CHECK(dOver.result.size == 0);
    SnapshotParts parts;
    REQUIRE(encodeFullSnapshot(over.content, parts)); // the oversize fallback is always there
    CHECK(parts.count >= 2);
}
} // TEST_SUITE("net/snapshot")
