// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The authoritative server (Task 20) in virtual time, second half: the snapshots it builds (events through the outbox,
// the packet limit, baselines, full parts), what it does when a link goes, and the input relay. The handshake, the
// inputs and the threads are MatchServerTest.cpp.
#include "core/Vec3.hpp"
#include "net/Clock.hpp"
#include "net/model/InputPipeline.hpp"
#include "net/model/SnapshotCodec.hpp"
#include "net/model/Wire.hpp"
#include "net/server/EventOutbox.hpp"
#include "net/server/MatchServer.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "net/transport/Transport.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/tools/ScriptedDriver.hpp"
#include "support/InputTestSupport.hpp"
#include "support/LoopbackTestSupport.hpp"
#include "support/MatchServerTestSupport.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <set>
#include <utility>
#include <vector>

using namespace kr::test;
using namespace kr::test::server;
using namespace kr::net;
using kr::sim::EventKind;
using kr::sim::InputCmd;
using kr::sim::SimEvent;
using kr::sim::Tick;
using kr::sim::WorldState;
namespace sim = kr::sim;
namespace core = kr::core;

TEST_SUITE("net/server") {
TEST_CASE("an event is sent once and gone when acked; an unacked one is resent after the RTT plus two ticks")
{
    Rig rig(2);
    FakeClient& acker = rig.join();
    FakeClient& laggard = rig.join(); // acks snapshot 20 and nothing after it
    acker.autoAck = true;
    laggard.autoAck = true;
    acker.sendUp(runOf(20, {cmd(0, 0, sim::kFireHeld | sim::kFirePressed)})); // seat 0 fires at tick 20
    rig.runToTick(21);
    laggard.autoAck = false;
    rig.runToTick(41);
    REQUIRE(rig.events.size() == 1);
    const SimEvent spawned = rig.events[0];
    CHECK(spawned.kind == EventKind::EntitySpawned);
    CHECK(spawned.tick == 20);
    CHECK(acker.events == std::set<SimEvent>{spawned});
    for (const Snap& s : acker.snaps) {
        CHECK(s.content.eventCount == (s.content.header.tick == 22 ? 1 : 0));
    }
    // The laggard: its RTT sample is 1 ms, so the timeout is 34.3 ms: not the next snapshot (33.3 ms), the one after.
    std::vector<Tick> carriers;
    for (const Snap& s : laggard.snaps) {
        if (s.content.eventCount > 0) {
            CHECK(s.content.events[0] == spawned);
            carriers.push_back(s.content.header.tick);
        }
    }
    CHECK(carriers == std::vector<Tick>{22, 26, 30, 34, 38});
    CHECK(rig.server->linkStats().at(0).eventsResent == 0);
    CHECK(rig.server->linkStats().at(1).eventsResent == 4);
    laggard.ack(38); // the event rode in 38: acked, it is gone
    rig.runToTick(50);
    for (const Snap& s : laggard.snaps) {
        CHECK((s.content.header.tick <= 40 || s.content.eventCount == 0));
    }
    CHECK(rig.server->linkStats().at(1).pendingEvents == 0);
}

TEST_CASE("events that do not fit a snapshot beside a near-full world wait for the next one, and none is lost")
{
    // Twelve mines hit kart 0 on tick 8 and eight more on tick 9 (40 events), while 48 bouncers and seven karts
    // appear between snapshots 8 and 10, which leaves the delta of snapshot 10 a few bytes under the packet limit.
    Rig rig;
    FakeClient& c = rig.join();
    c.autoAck = true;
    rig.runToTick(8);
    injectMines(*rig.server, 12);
    rig.runToTick(9);
    installStressWorld(*rig.server, 48);
    injectMines(*rig.server, 8);
    rig.runToTick(30);

    const Snap* s10 = c.snapAt(10);
    const Snap* s8 = c.snapAt(8);
    REQUIRE((s10 != nullptr && s8 != nullptr));
    CHECK_FALSE(s10->full);
    const DeltaEncodeResult bare = zeroEventDelta(*s10, *s8);
    REQUIRE(bare.fits);
    INFO("snapshot 10: " << bare.size << " B with no events, " << s10->size << " B sent, " << s10->content.eventCount
                         << " events");
    CHECK(bare.size > 1250); // near the limit: this is what leaves little room for events
    CHECK(bare.size <= kMaxPacketPayload);
    const ClientLinkStats stats = rig.server->linkStats().at(0);
    CHECK(stats.deferredEvents > 0);
    CHECK(s10->content.eventCount > 0);
    CHECK(s10->content.eventCount < 32);
    CHECK(s10->size <= kMaxPacketPayload);
    CHECK(stats.eventOverflow == 0);
    CHECK(rig.server->eventsDroppedInStep() == 0);
    // Every event of ticks 8 and 9 arrived, though not all in snapshot 10.
    size_t made = 0;
    for (const SimEvent& e : rig.events) {
        if (e.tick <= 26) {
            ++made;
            CHECK(c.events.contains(e));
        }
    }
    CHECK(made >= 40);
    CHECK(c.snap(12).content.eventCount > 0);
}

TEST_CASE("an oversize world falls back to full parts, with part 0's events marked sent, and skips no snapshot")
{
    Rig rig;
    FakeClient& c = rig.join();
    c.autoAck = true;
    c.sendUp(runOf(9, {cmd(0, 0, sim::kFireHeld | sim::kFirePressed)})); // a spawn event on tick 9, due at snapshot 10
    rig.runToTick(10);
    installStressWorld(*rig.server, 64);
    rig.runToTick(20);

    const Snap* s10 = c.snapAt(10);
    const Snap* s8 = c.snapAt(8);
    REQUIRE((s10 != nullptr && s8 != nullptr));
    CHECK(s10->full); // although the full set of tick 0 went out less than a second ago
    CHECK_FALSE(zeroEventDelta(*s10, *s8).fits);
    REQUIRE(s10->content.eventCount == 1);
    CHECK(s10->content.events[0].kind == EventKind::EntitySpawned);
    // Marked sent with part 0, the ack of snapshot 10 delivered it: it is never carried again.
    for (const Snap& s : c.snaps) {
        if (s.content.header.tick > 10) {
            CHECK(std::count(s.content.events.begin(), s.content.events.begin() + s.content.eventCount,
                             s10->content.events[0]) == 0);
        }
    }
    const ClientLinkStats stats = rig.server->linkStats().at(0);
    CHECK(stats.oversizeFallbacks >= 1);
    CHECK(stats.fullSnapshots == 1 + stats.oversizeFallbacks);
    CHECK(stats.skippedSnapshots == 0);
    for (size_t i = 0; i < c.snaps.size(); ++i) {
        CHECK(c.snaps[i].content.header.tick == 2 * i); // every even tick arrived, in order
    }
}

TEST_CASE("with no ack, full parts go out every min(1 s, resend timeout) (R19); the even ticks between are skipped")
{
    Rig rig(2);
    rig.server->setSeatBrain(1, [d = sim::mixedDriverFor(1, sim::Site::Open, 2)](
                                    const WorldState& w, uint8_t seat, Tick t) mutable { return d.think(w, seat, t); });
    FakeClient& c = rig.join(); // never acks
    rig.runToTick(150);
    const ClientLinkStats stats = rig.server->linkStats().at(0);
    // The outbox has no RTT sample before the first ack, so its timeout is kInitialRttUs + kResendSlackUs = 283.3 ms:
    // the first even tick that is that late after a full set is 18 ticks (300 ms) on, since 16 is only 266.7 ms.
    constexpr Tick kSetEvery = 18;
    static_assert(kSetEvery * 1'000'000 / 60 >= kInitialRttUs + kResendSlackUs);
    static_assert((kSetEvery - 2) * 1'000'000 / 60 < kInitialRttUs + kResendSlackUs);
    CHECK(stats.fullSnapshots == 9); // ticks 0, 18, ..., 144
    CHECK(stats.deltaSnapshots == 0);
    CHECK(stats.skippedSnapshots == 66); // the 75 even ticks 0-148, less the nine full sets
    REQUIRE(c.snaps.size() == 9);
    for (size_t i = 0; i < 9; ++i) {
        CHECK(c.snaps[i].full);
        CHECK(c.snaps[i].content.header.tick == kSetEvery * i);
        CHECK(c.snaps[i].content.header.baselineTick == kNoBaseline);
    }
    // The brain fires a rocket every other tick, and part 0 of a full set carries the events like a delta: the 32 that
    // a snapshot may, the rest waiting (the first set, on tick 0, had none yet).
    CHECK(c.snaps[0].content.eventCount == 0);
    CHECK(c.snaps[8].content.eventCount == kMaxEventsPerSnapshot);
}

TEST_CASE("a client whose join full set is lost gets full parts again after the resend timeout, not a second (R19)")
{
    Rig rig(1);
    FakeClient& c = rig.add();
    c.hello();
    // The pump that seats the client runs tick 0 as well, and sends snapshot 0 as a full set. Its parts are lost: the
    // client does not read them, as if the link had dropped them (the later packets cross a clean link).
    rig.clock.advanceUs(1000);
    rig.server->pump();
    TransportEvent lost;
    while (c.end->poll(lost)) {
    }
    REQUIRE(rig.server->linkStats().at(0).fullSnapshots == 1);
    REQUIRE(c.snaps.empty());

    // 16 is as far as the retry may not go: 266.7 ms is less than kInitialRttUs + kResendSlackUs = 283.3 ms, and the
    // old rule would have waited for tick 60.
    c.autoAck = true;
    rig.runToTick(18); // ticks 1-17 have run: 2-16 were skipped
    CHECK(c.snaps.empty());
    rig.runToTick(19);
    REQUIRE(c.snaps.size() == 1);
    CHECK(c.snaps[0].full);
    CHECK(c.snaps[0].content.header.tick == 18);
    CHECK(c.snaps[0].content.header.baselineTick == kNoBaseline);
    CHECK(rig.server->linkStats().at(0).skippedSnapshots == 8); // 2, 4, ..., 16

    // Its ack is the baseline: snapshot 20 is a delta against 18.
    rig.runToTick(21);
    const Snap& s20 = c.snap(20);
    CHECK_FALSE(s20.full);
    CHECK(s20.content.header.baselineTick == 18);
    c.autoAck = false; // snapshot 20 is the last it acks

    // Once it has acked, the one-full-set-per-second rule holds again: 20 leaves the ring at 84 and the next full set
    // is a second later, at 144, not the 283 ms that the retry takes.
    rig.runToTick(150);
    CHECK(c.snap(84).full);
    for (Tick t = 86; t <= 142; t += 2) {
        CHECK(c.snapAt(t) == nullptr);
    }
    CHECK(c.snap(144).full);
}

TEST_CASE("a client that has acked and then lost its baseline gets one full set a second, not one per resend timeout")
{
    Rig rig;
    FakeClient& c = rig.join();
    c.autoAck = true;
    rig.runToTick(21); // snapshots 0-20 are out, and acked as they arrived
    c.autoAck = false; // ... and 20 is the last ack
    rig.runToTick(215);
    // Snapshot 20 leaves the ring at 84, so from there every snapshot is a full set or skipped. The outbox has an RTT
    // sample (its timeout is about 50 ms), but the client has acked: R19 leaves it the one-per-second rule.
    std::vector<Tick> sets;
    for (const Snap& s : c.snaps) {
        if (s.content.header.tick > 82) {
            CHECK(s.full);
            sets.push_back(s.content.header.tick);
        }
    }
    CHECK(sets == std::vector<Tick>{84, 144, 204});
    CHECK(rig.server->linkStats().at(0).skippedSnapshots == 63); // the 65 even ticks 86-214, less 144 and 204
}

TEST_CASE("a snapshot is a delta against the newest acked snapshot, until that has left the ring")
{
    Rig rig;
    FakeClient& c = rig.join();
    c.autoAck = true;
    rig.runToTick(21);                               // snapshots 0-20 are out, and acked as they arrived
    c.autoAck = false;                               // ... and this is the last ack
    c.ack(18);                                       // an older one after it takes nobody back
    c.sendUp(runOf(100'000, {InputCmd{}}), 100'000); // nor does an ack of a snapshot that was never sent
    rig.runToTick(100);
    const Snap* s22 = c.snapAt(22);
    REQUIRE(s22 != nullptr);
    CHECK_FALSE(s22->full);
    CHECK(s22->content.header.baselineTick == 20);
    for (Tick t = 22; t <= 82; t += 2) { // 32 snapshots are kept: 20 is the oldest that 82 can still reach (age 62)
        const Snap* s = c.snapAt(t);
        REQUIRE(s != nullptr);
        CHECK_FALSE(s->full);
        CHECK(s->content.header.baselineTick == 20);
    }
    const Snap* s84 = c.snapAt(84);
    REQUIRE(s84 != nullptr); // 20 has left the ring, and the last full set was over a second ago
    CHECK(s84->full);
    CHECK(c.snapAt(86) == nullptr); // ... and now the second has to pass
}

TEST_CASE("an outbox that is never acked overflows at its capacity, and linkStats shows it")
{
    Rig rig(4);
    for (const uint8_t seat : {1, 2, 3}) {
        rig.server->setSeatBrain(
            seat, [d = sim::mixedDriverFor(seat, sim::Site::Open, 2)](const WorldState& w, uint8_t s, Tick t) mutable {
                return d.think(w, s, t);
            });
    }
    rig.join(); // seat 0, and it never acks: about three events a tick pile up for it
    rig.runToTick(150);
    const ClientLinkStats stats = rig.server->linkStats().at(0);
    CHECK(stats.eventOverflow > 0);
    CHECK(stats.pendingEventsHighWater == static_cast<size_t>(kOutboxCapacity));
    CHECK(stats.pendingEvents <= static_cast<size_t>(kOutboxCapacity));
}

TEST_CASE("a send to a client that has just disconnected fails: it is not an oversize, and it is not counted")
{
    Rig rig;
    FakeClient& c = rig.add(conditions(100'000)); // the server hears of its disconnect 100 ms late
    c.hello();
    c.autoAck = true;
    rig.runToTick(30);
    const ClientLinkStats before = rig.server->linkStats().at(0);
    REQUIRE(before.deltaSnapshots > 0);
    c.end->disconnect(0); // from now on send() is false at both ends, though the server has not polled Disconnected
    rig.runToTick(36);
    const ClientLinkStats during = rig.server->linkStats().at(0);
    CHECK(during.deltaSnapshots == before.deltaSnapshots);
    CHECK(during.fullSnapshots == before.fullSnapshots);
    CHECK(during.relays == before.relays);
    CHECK(during.oversizeFallbacks == 0);
    rig.runToTick(40);
    CHECK(rig.server->linkStats().at(0).pendingEvents == 0);
}

TEST_CASE("the events the step drops are summed over the match")
{
    Rig rig;
    rig.join();
    for (const Tick t : {8u, 9u}) {
        rig.runToTick(t);
        injectMines(*rig.server, 21); // 21 hits and 21 despawns on one tick: 42 events for a buffer of 32
    }
    rig.runToTick(12);
    CHECK(rig.server->eventsDroppedInStep() == 20);
}

TEST_CASE("a late joiner's relay leaves out the stale inputs of a seat that went quiet, and still goes")
{
    Rig rig(1);
    FakeClient& quiet = rig.join();
    quiet.sendUp(runFor(5, 8)); // and then nothing for 400 ticks: its newest stored input is 390 behind
    rig.runToTick(400);
    FakeClient& late = rig.join();
    late.autoAck = true;
    rig.runToTick(430);
    CHECK(rig.records[400].joinedSeats == 0b10); // the Hello was drained before tick 400
    REQUIRE_FALSE(late.snaps.empty());
    CHECK(late.snaps.front().full);
    CHECK(late.snaps.front().content.state.karts[1].active == 1);
    // Every odd tick from the join on carries a relay, though the first run it was owed cannot be sent (offset -390).
    REQUIRE(late.relays.size() >= 14);
    for (size_t i = 0; i < late.relays.size(); ++i) {
        CHECK(late.relays[i].serverTick == 401 + 2 * i);
        CHECK(late.relays[i].runCount == 0);
    }
    CHECK(quiet.relays.size() == 215); // the odd ticks 1-429, as ever
}

TEST_CASE("a relay holds the other seats' new inputs, each once, at most 4 to a run, and never the receiver's own")
{
    Rig rig(3);
    rig.server->setSeatBrain(2, [](const WorldState&, uint8_t, Tick t) mutable { return brainCmd(t); });
    FakeClient& a = rig.join();
    FakeClient& b = rig.join();
    a.sendUp(runFor(10, 13)); // four inputs at once, the most that one relay run carries
    b.sendUp(runFor(11, 14));
    rig.runToTick(6); // relays on ticks 1, 3 and 5
    a.sendUp(runFor(14, 15));
    b.sendUp(runFor(15, 16));
    rig.runToTick(10); // and on 7 and 9

    // Every input a client was told of, by seat, in the order it heard them.
    using Heard = std::vector<std::pair<Tick, InputCmd>>;
    const auto hear = [](const FakeClient& c, size_t& mostRuns) {
        std::array<Heard, sim::kMaxKarts> heard{};
        for (const InputRelayMsg& relay : c.relays) {
            CHECK(relay.serverTick % 2 == 1);
            mostRuns = std::max<size_t>(mostRuns, static_cast<size_t>(relay.runCount));
            for (int r = 0; r < relay.runCount; ++r) {
                const RelayRun& run = relay.runs[static_cast<size_t>(r)];
                CHECK(run.inputs.count <= kMaxRelayInputsPerSeat);
                for (int i = 0; i < run.inputs.count; ++i) {
                    heard[run.seat].emplace_back(run.inputs.firstTick + static_cast<Tick>(i),
                                                 run.inputs.cmds[static_cast<size_t>(i)]);
                }
            }
        }
        return heard;
    };
    const auto expected = [](Tick first, Tick last, InputCmd (*cmdOf)(Tick)) {
        Heard h;
        for (Tick t = first; t <= last; ++t) {
            h.emplace_back(t, cmdOf(t));
        }
        return h;
    };
    size_t aMostRuns = 0, bMostRuns = 0;
    const auto heardByA = hear(a, aMostRuns);
    const auto heardByB = hear(b, bMostRuns);
    CHECK(heardByA[0].empty()); // never its own seat
    CHECK(heardByB[1].empty());
    CHECK(heardByA[1] == expected(11, 16, cmdFor)); // the other player's inputs, each once
    CHECK(heardByB[0] == expected(10, 15, cmdFor));
    // The brain's, 12 ahead: the newest four at tick 1 (10-13), then what each relay finds new, to tick 21.
    CHECK(heardByA[2] == expected(10, 21, brainCmd));
    CHECK(heardByB[2] == expected(10, 21, brainCmd));
    CHECK(aMostRuns == 2); // a player's and the brain's in one relay
    CHECK(bMostRuns == 2);
}

TEST_CASE("a relay run exactly 128 ticks behind is still sent: it is the oldest the wire holds")
{
    Rig rig;
    FakeClient& quiet = rig.join();
    quiet.sendUp(runOf(11, {cmdFor(11)})); // the only input it ever sends
    rig.runToTick(138);
    FakeClient& late = rig.join(); // its first relay is on tick 139: 139 - 11 = 128
    rig.runToTick(142);
    REQUIRE_FALSE(late.relays.empty());
    const InputRelayMsg& first = late.relays.front();
    CHECK(first.serverTick == 139);
    REQUIRE(first.runCount == 1);
    CHECK(first.runs[0].seat == 0);
    CHECK(int64_t{first.runs[0].inputs.firstTick} - int64_t{first.serverTick} == -128);
    CHECK(first.runs[0].inputs.cmds[0] == cmdFor(11));
}
} // TEST_SUITE("net/server")
