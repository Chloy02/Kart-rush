// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The client half of the rollback netcode (Task 21): join and first sync, prediction without corrections, restore and
// replay on a late input or a changed state, the server's repeat of a lost input, resyncs (lead, stall, a move back
// that never re-records a tick), the lead and dilation, the RTT, the event ledger's bound, hostile packets and error
// smoothing; M5 (Task 6) adds the Welcome check (D5, B2), rotation smoothing in renderPose (D15) and a fuzz case. Every
// case but the Welcome check's runs the real client against a scripted fake server: Wire, the snapshot codec, the input
// pipeline and a reference Simulation stepped by the test, over a loopback link in virtual time. The server's seat 3 is
// the client's; seats 0 and 4 are other players whose inputs the server forwards 12 ticks ahead, unless a case hides
// them.
#include "net/client/PredictedClient.hpp"

#include "core/BuildFingerprint.hpp"
#include "core/MathUtil.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "net/Clock.hpp"
#include "net/client/InputRecord.hpp"
#include "net/model/InputPipeline.hpp"
#include "net/model/SnapshotCodec.hpp"
#include "net/model/Wire.hpp"
#include "net/server/MatchServer.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "net/transport/Transport.hpp"
#include "sim/Events.hpp"
#include "sim/Quantization.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/StateCodec.hpp"
#include "sim/Step.hpp"
#include "sim/WorldState.hpp"
#include "support/ClientTestRig.hpp"
#include "support/SnapshotTestPackets.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <span>
#include <utility>
#include <vector>

using namespace kr::net;
using kr::core::Vec3;
using kr::sim::EventKind;
using kr::sim::InputCmd;
using kr::sim::SimEvent;
using kr::sim::Tick;
using kr::sim::WorldState;

using namespace kr::test;
using namespace kr::test::client;

TEST_SUITE("net/client") {
TEST_CASE("join: Hello on the first pump, Welcome gives the seat, and only a complete full snapshot syncs")
{
    ManualClock clock;
    LoopbackHub hub(clock);
    const std::unique_ptr<Transport> serverEnd = hub.listen();
    const std::unique_ptr<Transport> clientEnd = hub.connect();
    PredictedClient client(ClientConfig{}, *clientEnd, clock,
                           [](const WorldState&, uint8_t, Tick t) { return ownInput(t); });
    std::vector<ReconcileRecord> reconciles;
    client.setReconcileLog([&](const ReconcileRecord& r) { reconciles.push_back(r); });
    clock.advanceUs(kMs);
    client.pump();

    TransportEvent event;
    REQUIRE(serverEnd->poll(event));
    CHECK(event.type == TransportEventType::Connected);
    REQUIRE(serverEnd->poll(event));
    REQUIRE(event.type == TransportEventType::Received);
    Hello hello;
    REQUIRE(decode(event.packet.view(), hello));
    CHECK(hello.buildFingerprint == kr::core::kBuildFingerprint);
    const PeerId peer = event.packet.peer;

    clock.advanceUs(40 * kMs);
    Welcome welcome;
    welcome.seat = kSeat;
    welcome.echoClientTimeUs = hello.clientTimeUs;
    std::array<uint8_t, kMaxPacketPayload> buffer{};
    REQUIRE(serverEnd->send(peer, Channel::Reliable, std::span<const uint8_t>(buffer).first(encode(welcome, buffer))));
    client.pump();
    CHECK(client.joined());
    CHECK(client.seat() == kSeat);
    CHECK_FALSE(client.synced());
    CHECK(client.stats().srttUs == 40 * kMs); // Hello to Welcome

    // The world at S = 10, and the packets of its full snapshot.
    constexpr Tick kS = 10;
    kr::sim::Simulation ref(provingGroundsWorld(), kr::sim::HandlingDef{}, 1);
    placeKarts(ref);
    kr::sim::EventBuffer events;
    const std::array<InputCmd, kr::sim::kMaxKarts> none{};
    for (Tick t = 0; t < kS; ++t) {
        events.clear();
        ref.advance(none, events);
    }
    const kr::sim::QuantizedWorld q = ref.quantizeNow();
    SnapshotContent content;
    content.header.tick = kS;
    content.state = q;
    content.inputs.occupiedSeats = kOccupied;
    for (InputRun& run : content.inputs.held) {
        run.firstTick = kS + 1;
    }
    SnapshotParts parts;
    REQUIRE(encodeFullSnapshot(content, parts));
    REQUIRE(parts.count >= 2);

    const auto deliver = [&](std::span<const uint8_t> bytes) {
        REQUIRE(serverEnd->send(peer, Channel::Snapshots, bytes));
        clock.advanceUs(kMs);
        client.pump();
    };
    // A delta against a snapshot the client has never held, and a first part on its own: nothing to sync to.
    SnapshotContent next = content;
    next.header.tick = kS + 2;
    next.state.tick = kS + 2;
    for (InputRun& run : next.inputs.held) {
        run.firstTick = kS + 3;
    }
    std::array<uint8_t, kMaxPacketPayload> delta{};
    const DeltaEncodeResult encoded = encodeDeltaSnapshot(next, q, delta);
    REQUIRE(encoded.fits);
    deliver(std::span<const uint8_t>(delta).first(encoded.size));
    CHECK_FALSE(client.synced());
    deliver(snapshot::part(parts, 0));
    CHECK_FALSE(client.synced());
    // Contract item 4: nothing is sent until the first complete snapshot.
    CHECK_FALSE(serverEnd->poll(event));

    for (int i = 1; i < parts.count; ++i) {
        deliver(snapshot::part(parts, i));
    }
    REQUIRE(client.synced());
    CHECK(client.predictedTick() >= initialPredictedTick(kS, client.stats().srttUs));
    REQUIRE(reconciles.size() == 1);
    CHECK(reconciles[0].snapshotTick == kS);
    CHECK(reconciles[0].trigger == ReplayTrigger::FirstSync);

    // The first InputUp: the first predicted tick, acknowledging the snapshot.
    REQUIRE(serverEnd->poll(event));
    InputUpMsg up;
    REQUIRE(event.packet.channel == Channel::Inputs);
    REQUIRE(decode(event.packet.view(), up));
    CHECK(up.inputs.firstTick + Tick(up.inputs.count) - 1 == initialPredictedTick(kS, client.stats().srttUs));
    CHECK(up.ackedSnapshot == std::optional<Tick>(kS));
}

TEST_CASE("a Reject stops the client: no seat, no sync, nothing sent")
{
    ManualClock clock;
    LoopbackHub hub(clock);
    const std::unique_ptr<Transport> serverEnd = hub.listen();
    const std::unique_ptr<Transport> clientEnd = hub.connect();
    PredictedClient client(ClientConfig{}, *clientEnd, clock, {});
    clock.advanceUs(kMs);
    client.pump();
    TransportEvent event;
    REQUIRE(serverEnd->poll(event));
    REQUIRE(serverEnd->poll(event));
    std::array<uint8_t, kMaxPacketPayload> buffer{};
    const size_t size = encode(Reject{RejectReason::MatchFull}, buffer);
    REQUIRE(serverEnd->send(event.packet.peer, Channel::Reliable, std::span<const uint8_t>(buffer).first(size)));
    for (int i = 0; i < 100; ++i) {
        clock.advanceUs(kMs);
        client.pump();
    }
    CHECK_FALSE(client.joined());
    CHECK_FALSE(client.synced());
    CHECK_FALSE(serverEnd->poll(event));
}

TEST_CASE(
    "no correction while every input is known: every trigger is None and the client matches the server bit for bit")
{
    Rig rig;
    rig.run(1'500'000);
    REQUIRE(rig.client.synced());
    // The karts are there and driving: active, and moved from their own spawn along its heading (1b's contract note).
    for (const uint8_t seat : {uint8_t{0}, kSeat, uint8_t{4}}) {
        const kr::sim::KartState& kart = rig.client.predicted().karts[seat];
        const kr::sim::SpawnPoint spawn = spawnOf(seat);
        CHECK(kart.active == 1);
        const float along = (kart.position.x - spawn.ground.x) * std::sin(spawn.yawRad) +
                            (kart.position.z - spawn.ground.z) * std::cos(spawn.yawRad);
        CHECK(along > 3.0f);
        CHECK(planarSpeed(kart) > 1.0f);
    }
    rig.run(4'500'000);
    const ClientStats& stats = rig.client.stats();
    CHECK(stats.corrections == 0);
    CHECK(stats.resyncs == 0);
    CHECK(stats.replayedTicks == 0);
    CHECK(stats.stalls == 0);
    CHECK(stats.malformedPackets == 0);
    REQUIRE(rig.reconciles.size() > 100);
    CHECK(rig.reconciles[0].trigger == ReplayTrigger::FirstSync);
    CHECK(rig.triggers(ReplayTrigger::None) == static_cast<int>(rig.reconciles.size()) - 1);
    // The server sends no snapshot until it has the client's ack (Task 20's baseline rule), so the first few even ticks
    // are skipped; after that every snapshot arrives, two ticks apart.
    CHECK(rig.server.skipped <= 8);
    for (size_t i = 1; i < rig.reconciles.size(); ++i) {
        CHECK(rig.reconciles[i].previousSnapshotTick == rig.reconciles[i - 1].snapshotTick);
        CHECK(rig.reconciles[i].snapshotTick > rig.reconciles[i - 1].snapshotTick);
        CHECK((i < 10 || rig.reconciles[i].snapshotTick == rig.reconciles[i - 1].snapshotTick + 2));
    }
    CHECK(std::ranges::all_of(rig.tickLog, [](const TickLogEntry& e) { return e.occupiedSeats == kOccupied; }));
    CHECK(rig.sampled.size() >= 300);
    // The whole run, tick by tick: what the client predicted is what the server had.
    const Tick first = rig.tickLog.front().tick;
    CHECK(rig.disagreements(first, rig.server.tick() - 1) == 0);
    CHECK(rig.server.tick() - first > 300);
    // Every tick after the first few ran on known inputs.
    const auto guessedLate = std::ranges::count_if(
        rig.tickLog, [&](const TickLogEntry& e) { return e.tick > rig.sampled.front() && e.guessedSeats != 0; });
    CHECK(guessedLate == 0);
}

TEST_CASE(
    "a late input restores the snapshot and replays: the client ends on the reference's state, and the ledger plays")
{
    // Seat 4 changes its steering on tick 41, and fires on tick 44; the server tells the client at snapshot 42.
    Rig rig;
    rig.server.hidden = FakeServer::Hidden{4, 41, 42};
    rig.run(3'000'000);

    const ReconcileRecord* record = rig.first(ReplayTrigger::StateMismatch);
    REQUIRE(record != nullptr);
    CHECK(record->snapshotTick == 42);
    CHECK(record->previousSnapshotTick == 40);
    CHECK(rig.triggers(ReplayTrigger::StateMismatch) == 1);
    CHECK(rig.triggers(ReplayTrigger::InputMismatch) == 0);
    CHECK(rig.triggers(ReplayTrigger::Resync) == 0);
    CHECK(rig.client.stats().corrections == 1);
    CHECK(rig.client.stats().replayedTicks > 3);
    REQUIRE(rig.client.stats().localCorrectionMeters.size() == 1);

    // The client's world at its present tick is the reference's, run on the same inputs.
    const Tick ownFrom = rig.sampled.front();
    CHECK(kr::sim::hashWorld(rig.client.predicted()) ==
          referenceHash(rig.client.predictedTick(), ownInput, othersInput, ownFrom));

    // Seat 4's rocket of tick 44 was not predicted, so the replay played it; the server then confirmed it, once.
    CHECK(count(rig.actions, LedgerActionKind::Play, EventKind::EntitySpawned, 44) == 1);
    CHECK(count(rig.actions, LedgerActionKind::Confirm, EventKind::EntitySpawned, 44) == 1);
    CHECK(count(rig.actions, LedgerActionKind::Cancel, EventKind::EntitySpawned, 44) == 0);
    // The play came from the replay, well before the server's confirmation (snapshot 46 is about 70 ms later).
    const int played = rig.pumpOf(LedgerActionKind::Play, EventKind::EntitySpawned, 44);
    const int confirmed = rig.pumpOf(LedgerActionKind::Confirm, EventKind::EntitySpawned, 44);
    REQUIRE(played > 0);
    CHECK(confirmed - played >= 30);
}

TEST_CASE("triggers are logged: an input-only difference is InputMismatch, a state difference is StateMismatch")
{
    Rig rig;
    SUBCASE("a state difference")
    {
        rig.server.hidden = FakeServer::Hidden{4, 41, 42};
        rig.run(2'500'000);
        REQUIRE(rig.triggers(ReplayTrigger::StateMismatch) == 1);
        CHECK(rig.triggers(ReplayTrigger::InputMismatch) == 0);
    }
    SUBCASE("an input difference after the snapshot")
    {
        // The change is on tick 50, after snapshot 46, whose state is right: only an input from 46 on differs.
        rig.server.others = [](uint8_t seat, Tick t) {
            InputCmd c = othersInput(seat, t);
            if (seat == 4) {
                c.steer = t < 50 ? 80 : -80;
            }
            return c;
        };
        rig.server.hidden = FakeServer::Hidden{4, 50, 46};
        rig.run(2'500'000);
        const ReconcileRecord* record = rig.first(ReplayTrigger::InputMismatch);
        REQUIRE(record != nullptr);
        CHECK(record->snapshotTick == 46);
        CHECK(rig.triggers(ReplayTrigger::InputMismatch) == 1);
        CHECK(rig.triggers(ReplayTrigger::StateMismatch) == 0);
        CHECK(rig.client.stats().corrections == 1);
    }
}

TEST_CASE(
    "a replay quantises before it writes history: the next snapshot, which matches the server, triggers no replay")
{
    Rig rig;
    rig.server.hidden = FakeServer::Hidden{4, 41, 42};
    rig.run(2'500'000);
    const auto at = std::ranges::find(rig.reconciles, ReplayTrigger::StateMismatch, &ReconcileRecord::trigger);
    REQUIRE(at != rig.reconciles.end());
    REQUIRE(at + 1 != rig.reconciles.end());
    CHECK((at + 1)->snapshotTick == 44);
    CHECK((at + 1)->trigger == ReplayTrigger::None);
    CHECK(rig.triggers(ReplayTrigger::StateMismatch) + rig.triggers(ReplayTrigger::InputMismatch) == 1);

    // The replay's own history at tick 44 is the server's quantised state: the entry its pass logged.
    const auto replayed =
        std::ranges::find_if(rig.tickLog, [](const TickLogEntry& e) { return e.tick == 44 && e.pass > 0; });
    REQUIRE(replayed != rig.tickLog.end());
    CHECK(replayed->hashAtTick == rig.server.hashAt.at(44));
}

TEST_CASE("the server repeating the client's own input: the replay of tick S uses the server's, and a prediction fades")
{
    // The client presses fire on tick 60. The press never reaches the server, which repeats the levels of tick 59 and
    // says so in snapshot 60. The client's state at 60 is right (a press acts when the tick is stepped), so only the
    // input differs.
    const InputFn own = [](Tick t) {
        InputCmd c = drive(kSeat, t);
        if (t == 60) {
            c.buttons = kr::sim::kFireHeld | kr::sim::kFirePressed;
        }
        return c;
    };
    Rig rig(40'000, own);
    rig.server.ignoreOwn = [](Tick t) { return t == 60; };
    rig.run(2'500'000);

    const ReconcileRecord* record = rig.first(ReplayTrigger::InputMismatch);
    REQUIRE(record != nullptr);
    CHECK(record->snapshotTick == 60);
    CHECK(rig.triggers(ReplayTrigger::InputMismatch) == 1);
    CHECK(rig.triggers(ReplayTrigger::StateMismatch) == 0);

    const InputCmd repeated = kr::sim::levelsOnly(canonicalInput(drive(kSeat, 59)));
    const auto replayed =
        std::ranges::find_if(rig.tickLog, [](const TickLogEntry& e) { return e.tick == 60 && e.pass > 0; });
    REQUIRE(replayed != rig.tickLog.end());
    CHECK(replayed->used[kSeat] == repeated);
    CHECK((replayed->guessedSeats & (1u << kSeat)) == 0); // the server said so: not a guess

    // The rocket the client played for tick 60 is cancelled, and never confirmed.
    CHECK(count(rig.actions, LedgerActionKind::Play, EventKind::EntitySpawned, 60) == 1);
    CHECK(count(rig.actions, LedgerActionKind::Cancel, EventKind::EntitySpawned, 60) == 1);
    CHECK(count(rig.actions, LedgerActionKind::Confirm, EventKind::EntitySpawned, 60) == 0);

    const InputFn truth = [&](Tick t) { return t == 60 ? repeated : own(t); };
    CHECK(kr::sim::hashWorld(rig.client.predicted()) ==
          referenceHash(rig.client.predictedTick(), truth, othersInput, rig.sampled.front()));
}

TEST_CASE("an unconfirmed prediction that no replay judges is cancelled once it is 1.5 s old (R6)")
{
    // The press on tick 61 is lost, and snapshot 62 starts the replay after it: the rocket of tick 61 is never judged
    // by a replay and never confirmed, so only the age bound can take it back.
    const InputFn own = [](Tick t) {
        InputCmd c = drive(kSeat, t);
        if (t == 61) {
            c.buttons = kr::sim::kFireHeld | kr::sim::kFirePressed;
        }
        return c;
    };
    Rig rig(40'000, own);
    rig.server.ignoreOwn = [](Tick t) { return t == 61; };
    rig.run(1'800'000); // the server is at about tick 100
    CHECK(count(rig.actions, LedgerActionKind::Play, EventKind::EntitySpawned, 61) == 1);
    CHECK(count(rig.actions, LedgerActionKind::Cancel, EventKind::EntitySpawned, 61) == 0);
    rig.run(1'500'000); // past tick 61 + 90 in a snapshot
    CHECK(rig.server.tick() > 61 + kEventCancelHorizonTicks + 2);
    CHECK(count(rig.actions, LedgerActionKind::Cancel, EventKind::EntitySpawned, 61) == 1);
    CHECK(count(rig.actions, LedgerActionKind::Confirm, EventKind::EntitySpawned, 61) == 0);
}

TEST_CASE("a sent tick is never re-recorded: a resync that moves the clock back reuses the recorded inputs")
{
    Rig rig(0); // an instant link: every ack is current, so after the move back nothing is unacknowledged
    rig.server.recordInputUps = true;
    rig.run(1'500'000);
    // A client told it is late runs 5% fast, and ends up well ahead of where its SRTT puts it.
    rig.server.lead = [](Tick, int8_t) { return int8_t{-1}; };
    rig.run(3'000'000);
    rig.server.lead = [](Tick, int8_t) { return int8_t{20}; };
    Tick before = 0, newest = 0;
    size_t upsBefore = 0, logBefore = 0;
    for (int i = 0; i < 200 && rig.client.stats().resyncs == 0; ++i) {
        before = rig.client.predictedTick();
        newest = rig.sampled.back();
        upsBefore = rig.server.inputUps.size();
        logBefore = rig.tickLog.size();
        rig.pumpOnce();
    }
    REQUIRE(rig.client.stats().resyncs == 1);
    CHECK(rig.client.predictedTick() + 3 <= before);
    rig.server.lead = {};
    rig.run(1'500'000);

    // The source was asked once for each tick, in order, however often the clock passed it.
    CHECK(std::ranges::adjacent_find(rig.sampled, std::ranges::greater_equal{}) == rig.sampled.end());
    CHECK(rig.sampled.back() > newest + 20); // and it carried on past the old newest
    // After the move back, the InputUps still went out, with the newest recorded input as a run of 1.
    const auto runsOfOne =
        std::count_if(rig.server.inputUps.begin() + static_cast<std::ptrdiff_t>(upsBefore), rig.server.inputUps.end(),
                      [&](const InputUpMsg& m) { return m.inputs.count == 1 && m.inputs.firstTick == newest; });
    CHECK(runsOfOne >= 2);
    CHECK(rig.client.stats().resyncs == 1);
    // The ticks the clock ran again after the move back are logged as a replay's, not as first runs.
    const auto after = rig.tickLog.begin() + static_cast<std::ptrdiff_t>(logBefore);
    CHECK(std::all_of(after, rig.tickLog.end(), [&](const TickLogEntry& e) { return e.tick > newest || e.pass > 0; }));
    CHECK(std::any_of(after, rig.tickLog.end(), [&](const TickLogEntry& e) { return e.tick == newest; }));
}

TEST_CASE("a resync passes every kart through the smoother (R7)")
{
    Rig rig(0);
    rig.run(1'500'000);
    rig.server.lead = [](Tick, int8_t) { return int8_t{-1}; };
    rig.run(3'000'000);
    rig.server.lead = [](Tick, int8_t) { return int8_t{20}; };
    for (int i = 0; i < 200 && rig.client.stats().resyncs == 0; ++i) {
        rig.pumpOnce();
    }
    REQUIRE(rig.client.stats().resyncs == 1);
    for (const uint8_t seat : {uint8_t{0}, kSeat, uint8_t{4}}) {
        const Vec3 offset = rig.client.renderPosition(seat) - rig.client.predicted().karts[seat].position;
        CHECK((kr::core::length(offset) > 0.05f || rig.client.smoother().visibleJumps(seat) > 0));
    }
}

TEST_CASE("a deep stall: a 2 s jump is one stall and one resync, never 120 ticks run at once")
{
    Rig rig;
    rig.run(1'500'000);
    REQUIRE(rig.client.synced());
    const Tick before = rig.client.predictedTick();
    const size_t sampledBefore = rig.sampled.size();
    const int64_t srttBefore = rig.client.stats().srttUs;
    rig.server.pause(); // nothing is sent during the jump
    rig.clock.advanceUs(2'000'000);
    rig.server.resume();
    rig.client.pump();
    CHECK(rig.client.stats().stalls == 1);
    CHECK(rig.client.stats().resyncs == 1);
    CHECK(rig.sampled.size() <= sampledBefore + 2);
    CHECK(rig.client.predictedTick() <= before + 3);
    // The snapshots that were queued during the jump are as old as it: not the link's RTT.
    CHECK(rig.client.stats().srttUs == srttBefore);

    rig.run(1'000'000);
    CHECK(rig.client.synced());
    CHECK(rig.client.stats().resyncs == 1);
    CHECK(rig.client.stats().stalls == 1);
    CHECK(rig.triggers(ReplayTrigger::Resync) == 1);
    CHECK(rig.disagreements(rig.server.tick() - 30, rig.server.tick() - 3) == 0);
}

TEST_CASE(
    "an alt-tab with a live server: the queued snapshots are processed, and the client resyncs without a correction")
{
    Rig rig;
    rig.run(1'500'000);
    REQUIRE(rig.client.synced());
    const Tick before = rig.client.predictedTick();
    // The client is not pumped for 2 s. The server runs on, and everything it sends queues up: deltas against a
    // baseline that the client could not acknowledge, then one full set a second.
    for (int i = 0; i < 2001; ++i) {
        rig.clock.advanceUs(kMs);
        rig.server.pump();
    }
    rig.client.pump();
    CHECK(rig.client.stats().stalls == 1);
    CHECK(rig.client.stats().snapshotsApplied > 40); // every queued snapshot was processed
    CHECK(rig.client.stats().corrections == 0);      // and none of them was replayed against a client that was behind
    CHECK(rig.client.stats().resyncs == 1);
    const ReconcileRecord* first = rig.first(ReplayTrigger::Resync);
    REQUIRE(first != nullptr);
    CHECK(first->snapshotTick >= before); // the newest snapshot is ahead of where the client stopped: it restarts there
    // This resync came with a snapshot, in the drain, so the pump's tick loop followed it: one tick past the first.
    CHECK(rig.client.predictedTick() == initialPredictedTick(first->snapshotTick, rig.client.stats().srttUs) + 1);

    // The newest snapshot of the stall is up to a second old (one full set a second), so the client is still behind the
    // server: the next snapshot is ahead of it, and it resyncs again. Two incidents of resync in all, and no more: the
    // stale lead that the server reports for 30 ticks after the first is ignored.
    rig.run(2'000'000);
    CHECK(rig.client.stats().resyncs == 2);
    CHECK(rig.triggers(ReplayTrigger::Resync) == 2);
    CHECK(rig.client.stats().corrections == 0);
    CHECK(rig.client.stats().stalls == 1);
    CHECK(rig.disagreements(rig.server.tick() - 30, rig.server.tick() - 3) == 0);
}

TEST_CASE("a snapshot older than the history is a resync, not a replay")
{
    Rig rig;
    rig.run(1'500'000);
    REQUIRE(rig.client.synced());
    // The server stops, and the client, which is not silent for 2 s, predicts on: more than 64 ticks past the last
    // snapshot it has, so that snapshot is out of its history when the server's next one arrives.
    rig.server.pause();
    rig.run(1'500'000);
    const Tick newest = rig.reconciles.back().snapshotTick;
    const size_t reconciled = rig.reconciles.size();
    REQUIRE(rig.client.predictedTick() > newest + 70);
    rig.server.resume();
    rig.run(150 * kMs);
    // That snapshot is a resync, not a replay of S against a history that no longer holds it. (What follows is not
    // pinned: the server dropped the inputs the client sent far ahead of it, so later snapshots do correct the client.)
    REQUIRE(rig.reconciles.size() > reconciled);
    CHECK(rig.reconciles[reconciled].snapshotTick > newest);
    CHECK(rig.reconciles[reconciled].trigger == ReplayTrigger::Resync);
    CHECK(rig.client.stats().stalls == 0);
}

TEST_CASE("relays carry the other seats' inputs beyond the snapshot's held run: at 200 ms RTT nothing is guessed")
{
    // 100 ms each way puts the client 15 ticks past the snapshot it has, beyond the 12 inputs a snapshot holds. (The
    // first ticks after the join are guessed whatever the relays do: this server tells nothing of ticks 13 and 14.)
    Rig rig(100'000);
    rig.server.forwardAhead = 24;
    rig.run(1'500'000);
    REQUIRE(rig.client.synced());
    const uint32_t corrections = rig.client.stats().corrections;
    rig.run(3'500'000);
    CHECK(rig.client.stats().corrections == corrections);
    CHECK(rig.client.stats().resyncs == 0);
    const Tick settled = rig.sampled.front() + 60;
    CHECK(std::ranges::all_of(rig.tickLog,
                              [&](const TickLogEntry& e) { return e.tick <= settled || e.guessedSeats == 0; }));
}

TEST_CASE("a snapshot that holds none of our inputs acknowledges nothing: the InputUps keep all 12")
{
    Rig rig;
    rig.server.recordInputUps = true;
    rig.server.noAck = true;
    rig.run(2'000'000);
    REQUIRE(rig.server.inputUps.size() > 60);
    for (size_t i = 15; i < rig.server.inputUps.size(); ++i) {
        CHECK(rig.server.inputUps[i].inputs.count == kMaxInputsPerPacket);
    }
}

TEST_CASE("several snapshots in one pump are all processed, and only the newest is reconciled")
{
    Rig rig;
    rig.run(1'500'000);
    const ClientStats before = rig.client.stats();
    const size_t reconciled = rig.reconciles.size();
    // The client is not pumped for 100 ms, so snapshots queue up, and then is.
    for (int i = 0; i < 100; ++i) {
        rig.clock.advanceUs(kMs);
        rig.server.pump();
    }
    rig.client.pump();
    CHECK(rig.client.stats().snapshotsApplied >= before.snapshotsApplied + 3);
    CHECK(rig.reconciles.size() == reconciled + 1);
    CHECK(rig.client.stats().resyncs == 0);
    // The six inputs it was late with reached the server late, so the client is corrected, and then agrees again.
    rig.run(1'000'000);
    CHECK(rig.client.stats().resyncs == 0);
    CHECK(rig.disagreements(rig.server.tick() - 30, rig.server.tick() - 3) == 0);
}

TEST_CASE("the first snapshots' unknown lead never resyncs, and leaves the rate alone")
{
    Rig rig;
    rig.server.lead = [](Tick, int8_t) { return kLeadUnknown; };
    rig.run(2'000'000);
    REQUIRE(rig.client.synced());
    CHECK(rig.client.stats().resyncs == 0);
    CHECK(rig.client.rate() == 1.0f);
}

TEST_CASE("one resync per incident: a lead that stays stale for 0.5 s after the resync is ignored")
{
    Rig rig;
    // From snapshot 100 the server reports a lead of 20 for 30 ticks: the pre-resync samples of its window.
    rig.server.lead = [](Tick s, int8_t measured) { return (s >= 100 && s < 130) ? int8_t{20} : measured; };
    rig.run(4'000'000);
    CHECK(rig.server.tick() > 160);
    CHECK(rig.client.stats().resyncs == 1);
    CHECK(rig.triggers(ReplayTrigger::Resync) == 1);
    const ReconcileRecord* record = rig.first(ReplayTrigger::Resync);
    REQUIRE(record != nullptr);
    CHECK(record->snapshotTick == 100);
}

TEST_CASE("the step uses the canonical input: steer -128 is -127 in the history, the record and the step")
{
    const InputFn hostile = [](Tick) {
        InputCmd c;
        c.steer = -128;
        c.throttle = -128;
        return c;
    };
    Rig rig(40'000, hostile);
    rig.run(2'000'000);
    REQUIRE(rig.sampled.size() > 40);
    int checked = 0;
    for (const TickLogEntry& e : rig.tickLog) {
        if (std::ranges::find(rig.sampled, e.tick) != rig.sampled.end()) {
            CHECK(e.used[kSeat].steer == -127);
            CHECK(e.used[kSeat].throttle == -127);
            ++checked;
        }
    }
    CHECK(checked > 40);
    // The server's echo is the canonical value, so it contradicts nothing.
    CHECK(rig.client.stats().corrections == 0);
    CHECK(rig.triggers(ReplayTrigger::InputMismatch) == 0);
}

TEST_CASE("SRTT tracks the echoes, and a forced resync computes its predicted tick from it")
{
    Rig rig;
    // Every snapshot echoes a time that is 150 ms old when it arrives (110 ms when it is sent, and 40 ms on the link);
    // the link itself is 80 ms round trip.
    rig.server.echo = [](int64_t now, uint16_t) { return static_cast<uint16_t>((now - 110 * kMs) / kMs); };
    rig.run(4'000'000);
    CHECK(rig.client.stats().srttUs >= 145 * kMs);
    CHECK(rig.client.stats().srttUs <= 155 * kMs);

    rig.server.lead = [](Tick, int8_t) { return int8_t{20}; };
    for (int i = 0; i < 200 && rig.client.stats().resyncs == 0; ++i) {
        rig.pumpOnce();
    }
    REQUIRE(rig.client.stats().resyncs == 1);
    const ReconcileRecord* record = rig.first(ReplayTrigger::Resync);
    REQUIRE(record != nullptr);
    // The resync's pump runs no tick: the clock restarts at the first predicted tick.
    CHECK(rig.client.predictedTick() == initialPredictedTick(record->snapshotTick, rig.client.stats().srttUs));
}

TEST_CASE("SRTT: the Welcome gives the first sample, and each echo moves it by an eighth (RFC 6298)")
{
    // A Welcome that echoes the Hello's time 200 ms early makes a first sample of 280 ms; the link is 80 ms.
    Rig rig;
    rig.server.welcomeSkewUs = 200 * kMs;
    for (int i = 0; i < 1000 && !rig.client.joined(); ++i) {
        rig.pumpOnce();
    }
    REQUIRE(rig.client.joined());
    CHECK(rig.client.stats().srttUs == 280 * kMs); // the first sample replaces the initial value
    // Then one echo at a time: 280 + (about 85 - 280) / 8 is about 256 ms after the first.
    for (int i = 0; i < 2000 && rig.client.stats().srttUs == 280 * kMs; ++i) {
        rig.pumpOnce();
    }
    CHECK(rig.client.stats().srttUs > 250 * kMs);
    CHECK(rig.client.stats().srttUs < 262 * kMs);
    // And the echoes pull it to the link's RTT.
    rig.run(5'000'000);
    CHECK(rig.client.stats().srttUs > 75 * kMs);
    CHECK(rig.client.stats().srttUs < 110 * kMs);
}

TEST_CASE("an RTT sample beyond 900 ms is clamped, so the first replay stays inside the history")
{
    // A Welcome that echoes the Hello's time 2 s early: a first sample of 2.08 s.
    Rig rig;
    rig.server.welcomeSkewUs = 2'000'000;
    for (int i = 0; i < 1000 && !rig.client.joined(); ++i) {
        rig.pumpOnce();
    }
    REQUIRE(rig.client.joined());
    CHECK(rig.client.stats().srttUs == 900'000);
    for (int i = 0; i < 1000 && !rig.client.synced(); ++i) {
        rig.pumpOnce();
    }
    REQUIRE(rig.client.synced());
    // 54 ticks of RTT and the lead of 3 past the snapshot: inside the 64 ticks of history, so S is still in it.
    const Tick snapshot = rig.reconciles.front().snapshotTick;
    CHECK(rig.client.predictedTick() >= initialPredictedTick(snapshot, 900'000));
    CHECK(rig.client.predictedTick() - snapshot < kHistoryTicks);
}

TEST_CASE("the ledger stays bounded: no key older than the predicted tick - 184, and its actions are drained")
{
#ifdef KR_SANITIZE
    constexpr int64_t kRunUs = 12'000'000; // the ASan build is slow: 12 s still holds many times the ledger's horizon
#else
    constexpr int64_t kRunUs = 60'000'000;
#endif
    Rig rig(40'000, ownInput, false);
    size_t mostKeys = 0;
    size_t mostActions = 0;
    rig.run(kRunUs, [&] {
        mostKeys = std::max(mostKeys, rig.client.ledger().size());
        mostActions = std::max(mostActions, rig.client.ledger().actions().size());
    });
    REQUIRE(rig.client.synced());
    CHECK(rig.actions.size() > 200); // plenty of events went through it
    const std::optional<Tick> oldest = rig.client.ledger().oldestKeyTick();
    REQUIRE(oldest.has_value());
    CHECK(*oldest + kHistoryTicks + kLedgerForgetMarginTicks >= rig.client.predictedTick());
    CHECK(rig.client.ledger().size() > 0);
    CHECK(mostKeys < 400);
    // Cleared at the start of each pump, so a pump's actions are all that is ever held.
    CHECK(mostActions < 20);
    CHECK(rig.client.stats().resyncs == 0);
}

TEST_CASE("hostile and redundant packets are counted and dropped, and change nothing")
{
    Rig rig;
    rig.run(1'500'000);
    REQUIRE(rig.client.synced());
    REQUIRE_FALSE(rig.server.firstFull.empty());
    const ClientStats before = rig.client.stats();
    const auto malformedBy = [&](Channel channel, std::span<const uint8_t> bytes) {
        const uint32_t was = rig.client.stats().malformedPackets;
        REQUIRE(rig.server.sendRaw(channel, bytes));
        rig.run(50 * kMs); // across the 40 ms link
        return rig.client.stats().malformedPackets - was;
    };

    // A first part cut short, even though it is newer than any snapshot.
    snapshot::Bits cut;
    snapshot::partHeader(cut, 5'000'000, 0, 2).u(0, 3);
    CHECK(malformedBy(Channel::Snapshots, cut.bytes()) == 1);
    // A full snapshot with an even PCG increment: its part 0 is fine, and the whole is rejected.
    snapshot::Bits even, entities;
    snapshot::rawPartZero(even, 5'000'001, 2, 2, 0, snapshot::inactiveKart0);
    snapshot::rawEntityPart(entities, 5'000'001, 1, 2, 0, 0, {});
    CHECK(malformedBy(Channel::Snapshots, even.bytes()) + malformedBy(Channel::Snapshots, entities.bytes()) >= 1);
    // An unknown type, nothing at all, a snapshot on the wrong channel and a relay that stops short.
    CHECK(malformedBy(Channel::Snapshots, std::vector<uint8_t>{0x63, 1, 2, 3}) == 1);
    CHECK(malformedBy(Channel::Snapshots, std::vector<uint8_t>{}) == 1);
    CHECK(malformedBy(Channel::Reliable, rig.server.firstFull[0]) == 1);
    CHECK(malformedBy(Channel::Inputs, std::vector<uint8_t>{static_cast<uint8_t>(MessageType::InputRelay), 1, 2}) == 1);
    CHECK(malformedBy(Channel::Inputs, std::vector<uint8_t>{static_cast<uint8_t>(MessageType::Hello), 1}) == 1);

    // Snapshots it already has are stale: counted, and not applied again.
    const uint32_t staleBefore = rig.client.stats().staleSnapshots;
    const uint32_t malformedBefore = rig.client.stats().malformedPackets;
    for (const std::vector<uint8_t>& packet : rig.server.firstFull) {
        REQUIRE(rig.server.sendRaw(Channel::Snapshots, packet));
    }
    rig.run(50 * kMs);
    CHECK(rig.client.stats().staleSnapshots > staleBefore);
    CHECK(rig.client.stats().malformedPackets == malformedBefore); // stale is normal traffic, not a malformed packet

    CHECK(rig.client.stats().corrections == before.corrections);
    CHECK(rig.client.stats().resyncs == before.resyncs);
    rig.run(1'000'000);
    CHECK(rig.client.stats().corrections == 0);
    CHECK(rig.disagreements(rig.server.tick() - 30, rig.server.tick() - 3) == 0);
}

TEST_CASE("smoothing: across a 1 m correction the rendered kart moves under 0.15 m a tick beyond the sim's own motion")
{
    Rig rig;
    rig.server.tamper = [](WorldState& w, Tick t) {
        if (t == 60) {
            w.karts[kSeat].position.x += 1.0f; // the server's kart is a metre from where the client has it
        }
    };
    struct Sample {
        Tick tick;
        Vec3 sim, render, velocity;
    };
    std::vector<Sample> samples;
    rig.run(3'000'000, [&] {
        const Tick tick = rig.client.predictedTick();
        if (rig.client.synced() && (samples.empty() || samples.back().tick != tick)) {
            samples.push_back({tick, rig.client.predicted().karts[kSeat].position, rig.client.renderPosition(kSeat),
                               rig.client.predicted().karts[kSeat].velocity});
        }
    });
    REQUIRE(rig.client.stats().localCorrectionMeters.size() == 1);
    const float raw = rig.client.stats().localCorrectionMeters[0];
    CHECK(raw > 0.9f);
    CHECK(raw < 1.1f);
    float worstRender = 0.0f, worstSim = 0.0f;
    for (size_t i = 1; i < samples.size(); ++i) {
        if (samples[i].tick != samples[i - 1].tick + 1) {
            continue;
        }
        const Vec3 own = samples[i].velocity * kr::sim::kDt;
        worstRender = std::max(worstRender, kr::core::length((samples[i].render - samples[i - 1].render) - own));
        worstSim = std::max(worstSim, kr::core::length((samples[i].sim - samples[i - 1].sim) - own));
    }
    CHECK(worstSim > 0.8f); // the sim itself jumped by a metre
    CHECK(worstRender < 0.15f);
    CHECK(rig.client.smoother().visibleJumps(kSeat) == 0); // smoothed, not snapped
    // And the offset has gone: 2 s later the kart is drawn where the sim has it.
    CHECK(kr::core::length(rig.client.renderPosition(kSeat) - rig.client.predicted().karts[kSeat].position) == 0.0f);
}

TEST_CASE("dilation: a lead of 0 runs the clock at 1.04 and sends 62-63 InputUps a second; -128 changes nothing")
{
    Rig rig;
    rig.server.lead = [](Tick, int8_t) { return int8_t{0}; };
    rig.run(2'000'000);
    CHECK(rig.client.rate() == doctest::Approx(1.04f));
    CHECK(rig.client.stats().rate == doctest::Approx(1.04f));
    const uint32_t upsBefore = rig.server.inputUpCount;
    rig.run(5'000'000);
    const double perSecond = static_cast<double>(rig.server.inputUpCount - upsBefore) / 5.0;
    CHECK(perSecond >= 62.0);
    CHECK(perSecond <= 63.0);

    rig.server.lead = [](Tick, int8_t) { return kLeadUnknown; };
    rig.run(1'000'000);
    CHECK(rig.client.rate() == doctest::Approx(1.04f));
    CHECK(rig.client.stats().resyncs == 0);
}

TEST_CASE("InputRecord: applied beats own beats forwarded beats a guess of the levels; the first value stands")
{
    InputRecord record(kSeat);
    const auto cmd = [](int8_t steer, uint8_t buttons) {
        InputCmd c;
        c.steer = steer;
        c.buttons = buttons;
        c.charge = (buttons & kr::sim::kFireReleased) != 0 ? 9 : 0;
        return c;
    };
    const uint8_t press = kr::sim::kFireHeld | kr::sim::kFirePressed;

    // Nothing known: an all-zero guess.
    CHECK(record.best(0, 100).guessed);
    CHECK(record.best(0, 100).cmd == InputCmd{});
    // Forwarded input for another seat, then a guess for the ticks after it: only the levels carry on.
    record.setForwarded(0, 100, cmd(30, press));
    CHECK_FALSE(record.best(0, 100).guessed);
    CHECK(record.best(0, 100).cmd == cmd(30, press));
    CHECK(record.best(0, 103).guessed);
    CHECK(record.best(0, 103).cmd == cmd(30, kr::sim::kFireHeld));
    // The first value wins, forwarded or applied; applied beats forwarded.
    record.setForwarded(0, 100, cmd(-30, 0));
    CHECK(record.best(0, 100).cmd == cmd(30, press));
    record.setApplied(0, 100, cmd(7, 0));
    record.setApplied(0, 100, cmd(8, 0));
    CHECK(record.best(0, 100).cmd == cmd(7, 0));
    CHECK_FALSE(record.best(0, 100).guessed);
    // The own seat: own beats forwarded (even a hostile one that came first), and applied beats own.
    record.setForwarded(kSeat, 200, cmd(55, 0));
    record.setOwn(200, cmd(-20, 0));
    CHECK(record.best(kSeat, 200).cmd == cmd(-20, 0));
    record.setApplied(kSeat, 200, cmd(1, 0));
    CHECK(record.best(kSeat, 200).cmd == cmd(1, 0));
    // setOwn writes the own seat only, and canonicalises.
    record.setOwn(300, cmd(-128, 0));
    CHECK(record.best(kSeat, 300).cmd.steer == -127);
    CHECK(record.best(0, 300).guessed);
    // 64 ticks: a tick a lap behind is gone, and an older write to a slot a later lap has taken is ignored.
    record.setForwarded(4, 10, cmd(5, 0));
    record.setForwarded(4, 10 + 64, cmd(6, 0));
    CHECK(record.best(4, 10 + 64).cmd == cmd(6, 0));
    CHECK(record.best(4, 10).guessed);
    record.setForwarded(4, 10, cmd(99, 0));
    CHECK(record.best(4, 10 + 64).cmd == cmd(6, 0));
    // A seat out of range is ignored, and answers with a guess.
    record.setForwarded(9, 5, cmd(1, 0));
    CHECK(record.best(9, 5).guessed);
}

TEST_CASE("the client is small enough for a small thread stack: its decoder is on the heap")
{
    CHECK(sizeof(PredictedClient) < 64 * 1024);
    CHECK(sizeof(SnapshotDecoder) > 64 * 1024);
}
// ---- M5 Task 6: the Welcome check (D5, review B2), orientation smoothing in renderPose (D15), and the fuzz case ----

namespace {

struct WelcomeOutcome {
    bool joined = false, rejected = false, synced = false;
};

// A real MatchServer with `server` and one client with `client`, on an instant loopback, for 1 s.
WelcomeOutcome welcomeBetween(MatchConfig server, ClientConfig client)
{
    ManualClock clock;
    LoopbackHub hub(clock);
    const std::unique_ptr<Transport> serverEnd = hub.listen();
    const std::unique_ptr<Transport> clientEnd = hub.connect();
    server.expectedSeats = 1;
    const auto match = std::make_unique<MatchServer>(std::move(server), *serverEnd, clock);
    PredictedClient c(std::move(client), *clientEnd, clock, {});
    for (int i = 0; i < 1000; ++i) {
        clock.advanceUs(kMs);
        match->pump();
        c.pump();
    }
    return {c.joined(), c.rejected(), c.synced()};
}

kr::sim::MatchRules rulesOf(bool combat, uint32_t matchTicks)
{
    kr::sim::MatchRules r;
    r.combat = combat;
    r.matchTicks = matchTicks;
    return r;
}

[[nodiscard]] double degreesBetween(kr::core::Quat a, kr::core::Quat b)
{
    const double dot = std::fabs(static_cast<double>(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w));
    return 2.0 * std::acos(std::min(dot, 1.0)) * 180.0 / 3.14159265358979323846;
}

} // namespace

TEST_CASE("Welcome check (B2): with combat on, a Welcome of another match length is refused, and never syncs")
{
    MatchConfig server;
    server.rules = rulesOf(true, 1200);
    ClientConfig client;
    client.rules = rulesOf(true, 1800);
    const WelcomeOutcome o = welcomeBetween(server, client);
    CHECK(o.rejected);
    CHECK_FALSE(o.synced);
    CHECK_FALSE(o.joined);

    // The same length syncs: the refusal above is the length's.
    client.rules.matchTicks = 1200;
    const WelcomeOutcome same = welcomeBetween(server, client);
    CHECK_FALSE(same.rejected);
    CHECK(same.synced);
}

TEST_CASE("Welcome check (B2): with combat off the length has no effect, so another one is accepted")
{
    MatchConfig server;
    server.rules = rulesOf(false, 1200);
    const WelcomeOutcome o = welcomeBetween(server, ClientConfig{});
    CHECK_FALSE(o.rejected);
    CHECK(o.synced);
}

TEST_CASE("Welcome check (D5): another arena, or combat on one end only, is refused")
{
    ClientConfig otherArena;
    otherArena.arenaId = 255;
    const WelcomeOutcome arena = welcomeBetween(MatchConfig{}, otherArena);
    CHECK(arena.rejected);
    CHECK_FALSE(arena.synced);

    MatchConfig combat;
    combat.rules.combat = true;
    const WelcomeOutcome oneSided = welcomeBetween(combat, ClientConfig{});
    CHECK(oneSided.rejected);
    CHECK_FALSE(oneSided.synced);
}

TEST_CASE("Welcome check (B2): the rig's default-built Welcome{} matches ClientConfig{}, and syncs")
{
    Rig rig;
    rig.run(1'500'000);
    CHECK(rig.client.joined());
    CHECK_FALSE(rig.client.rejected());
    CHECK(rig.client.synced());
}

TEST_CASE(
    "D15: renderPose smooths a 30 degree rotation correction: the drawn kart turns a few degrees a tick while the "
    "sim jumps, and settles on the sim's rotation")
{
    Rig rig;
    const kr::core::Quat turn{0.0f, 0.25881904f, 0.0f, 0.96592583f}; // 30 degrees about +Y
    rig.server.tamper = [turn](WorldState& w, Tick t) {
        if (t == 60) {
            w.karts[kSeat].orientation = kr::core::normalized(turn * w.karts[kSeat].orientation);
        }
    };
    struct Sample {
        Tick tick;
        kr::core::Quat sim, drawn;
    };
    std::vector<Sample> samples;
    rig.run(3'000'000, [&] {
        const Tick tick = rig.client.predictedTick();
        if (rig.client.synced() && (samples.empty() || samples.back().tick != tick)) {
            samples.push_back({tick, kr::core::normalized(rig.client.predicted().karts[kSeat].orientation),
                               rig.client.renderPose(kSeat, 1.0f).rotation});
        }
    });
    REQUIRE(rig.client.stats().corrections >= 1);
    double worstSim = 0.0, worstDrawn = 0.0;
    for (size_t i = 1; i < samples.size(); ++i) {
        if (samples[i].tick != samples[i - 1].tick + 1) {
            continue;
        }
        worstSim = std::max(worstSim, degreesBetween(samples[i].sim, samples[i - 1].sim));
        worstDrawn = std::max(worstDrawn, degreesBetween(samples[i].drawn, samples[i - 1].drawn));
    }
    CHECK(worstSim > 25.0); // the sim itself turned by 30 degrees in one tick
    CHECK(worstDrawn < 8.0);
    // 2 s later the offset has gone: the kart is drawn exactly at the sim's rotation.
    const kr::core::Quat sim = kr::core::normalized(rig.client.predicted().karts[kSeat].orientation);
    const kr::core::Quat drawn = rig.client.renderPose(kSeat, 1.0f).rotation;
    CHECK(drawn.x == sim.x);
    CHECK(drawn.y == sim.y);
    CHECK(drawn.z == sim.z);
    CHECK(drawn.w == sim.w);
}

TEST_CASE("fuzz: 20,000 mutated and truncated snapshot, relay, Welcome and Reject packets into a joined client: no "
          "crash, and the malformed count rises")
{
    Rig rig(0);
    rig.run(1'000'000);
    REQUIRE(rig.client.synced());
    REQUIRE_FALSE(rig.server.firstFull.empty());

    std::vector<std::pair<Channel, std::vector<uint8_t>>> bases;
    for (const std::vector<uint8_t>& part : rig.server.firstFull) {
        bases.emplace_back(Channel::Snapshots, part); // the full parts: every entity and kart field
    }
    std::array<uint8_t, kMaxPacketPayload> buffer{};
    InputRelayMsg relay;
    relay.serverTick = rig.server.tick();
    for (const uint8_t seat : {uint8_t{0}, uint8_t{4}}) {
        RelayRun& run = relay.runs[static_cast<size_t>(relay.runCount++)];
        run.seat = seat;
        run.inputs.firstTick = relay.serverTick + 1;
        run.inputs.count = 4;
        for (int k = 0; k < 4; ++k) {
            run.inputs.cmds[static_cast<size_t>(k)] = othersInput(seat, relay.serverTick + 1 + Tick(k));
        }
    }
    const auto add = [&](Channel channel, size_t size) {
        REQUIRE(size > 0);
        bases.emplace_back(channel,
                           std::vector<uint8_t>(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(size)));
    };
    add(Channel::Inputs, encode(relay, buffer));
    Welcome welcome;
    welcome.seat = kSeat;
    add(Channel::Reliable, encode(welcome, buffer));
    add(Channel::Reliable, encode(Reject{RejectReason::MatchFull}, buffer));

    std::mt19937_64 rng(1); // the raw engine's output is the same everywhere; no distribution is used
    const uint32_t before = rig.client.stats().malformedPackets;
    int sent = 0;
    while (sent < 20'000) {
        for (int k = 0; k < 100; ++k) {
            const auto& base = bases[rng() % bases.size()];
            Channel channel = rng() % 8 == 0 ? static_cast<Channel>(rng() % 3) : base.first;
            std::vector<uint8_t> bytes = base.second;
            for (uint64_t m = 1 + rng() % 4; m > 0; --m) {
                switch (rng() % 4) {
                case 0: // flip a bit
                    if (!bytes.empty()) {
                        bytes[rng() % bytes.size()] ^= static_cast<uint8_t>(1u << (rng() % 8));
                    }
                    break;
                case 1: // a random byte
                    if (!bytes.empty()) {
                        bytes[rng() % bytes.size()] = static_cast<uint8_t>(rng());
                    }
                    break;
                case 2: // truncated
                    bytes.resize(rng() % (bytes.size() + 1));
                    break;
                default: // extended
                    for (uint64_t extra = 1 + rng() % 8; extra > 0; --extra) {
                        bytes.push_back(static_cast<uint8_t>(rng()));
                    }
                    break;
                }
            }
            // A well-formed Reject ends the client's match on purpose: it is not a malformed packet.
            Reject reject;
            if (channel == Channel::Reliable && decode(bytes, reject)) {
                continue;
            }
            sent += rig.server.sendRaw(channel, bytes) ? 1 : 0; // a packet over the payload limit is never sent
        }
        rig.pumpOnce();
    }
    rig.run(50 * kMs);
    MESSAGE("malformed: " << rig.client.stats().malformedPackets - before << " of " << sent);
    CHECK(rig.client.stats().malformedPackets > before + 5'000);
    CHECK_FALSE(rig.client.rejected());
    CHECK(rig.client.connected());
}
} // TEST_SUITE("net/client")
