// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The authoritative server (Task 20) in virtual time, first half: the handshake and the start, the inputs it takes and
// echoes, the lead and the acks, the hostile peer, the scripted seats and the server thread. Every case drives the
// server only through its public API and reads what a client would receive, so none depends on how the server is built
// inside. The snapshots and the relay are MatchServerSnapshotTest.cpp; the real-time half is ServerRealtimeTest.cpp.
#include "net/server/MatchServer.hpp"

#include "core/BuildFingerprint.hpp"
#include "core/MathUtil.hpp"
#include "core/Rng.hpp"
#include "core/Vec3.hpp"
#include "net/Clock.hpp"
#include "net/model/InputPipeline.hpp"
#include "net/model/SnapshotCodec.hpp"
#include "net/model/Wire.hpp"
#include "net/server/MatchServerThread.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "net/transport/Transport.hpp"
#include "sim/Quantization.hpp"
#include "sim/SimTypes.hpp"
#include "sim/StateCodec.hpp"
#include "sim/Step.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/tools/ScriptedDriver.hpp"
#include "sim/world/ProvingGrounds.hpp"
#include "support/InputTestSupport.hpp"
#include "support/MatchServerTestSupport.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <memory>
#include <optional>
#include <span>
#include <thread>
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
TEST_CASE("seats are given in order, and a full match answers Reject MatchFull")
{
    Rig rig(8);
    for (size_t i = 0; i < 8; ++i) {
        FakeClient& c = rig.join();
        REQUIRE(c.welcome.has_value());
        CHECK(c.welcome->seat == i);
        CHECK(c.welcome->matchSeed == 1);
    }
    CHECK(rig.server->started());
    const std::vector<ClientLinkStats> stats = rig.server->linkStats();
    REQUIRE(stats.size() == 8);
    for (size_t i = 0; i < 8; ++i) {
        CHECK(stats[i].seat == i);
    }
    FakeClient& ninth = rig.join();
    CHECK_FALSE(ninth.welcome.has_value());
    CHECK(ninth.reject == RejectReason::MatchFull);
    for (const auto& c : rig.clients) {
        CHECK(c->packets > 0);
    }
}

TEST_CASE("another protocol version or build gets Reject VersionMismatch, and takes no seat")
{
    Rig rig(2);
    FakeClient& other = rig.add();
    SUBCASE("a later protocol version") // re-pin: 2 is ours since M3 (protocol 1 is net/match-section's case)
    {
        other.hello(static_cast<uint16_t>(kProtocolVersion + 1));
    }
    SUBCASE("another build")
    {
        other.hello(kProtocolVersion, core::kBuildFingerprint ^ 1);
    }
    rig.pump();
    CHECK_FALSE(other.welcome.has_value());
    CHECK(other.reject == RejectReason::VersionMismatch);
    FakeClient& good = rig.join();
    REQUIRE(good.welcome.has_value());
    CHECK(good.welcome->seat == 0);
}

TEST_CASE("a second Hello from a seated client is dropped: no second seat and no second Welcome")
{
    Rig rig(2);
    FakeClient& a = rig.join();
    a.hello();
    for (int i = 0; i < 5; ++i) {
        rig.pump();
    }
    REQUIRE(a.welcome.has_value());
    CHECK(a.welcome->seat == 0);
    CHECK(a.packets == 1); // the one Welcome
    FakeClient& b = rig.join();
    CHECK(b.welcome->seat == 1); // the repeat took no seat
    CHECK(rig.server->linkStats().size() == 2);
}

TEST_CASE("expectedSeats 0 still waits for a seat: a match of nobody has no use for a clock")
{
    Rig rig(0);
    for (int i = 0; i < 20; ++i) {
        rig.pump();
    }
    CHECK_FALSE(rig.server->started());
    CHECK(rig.server->tick() == 0);
    rig.join();
    CHECK(rig.server->started());
    CHECK(rig.server->tick() == 1);
}

TEST_CASE("a brain set after the start is refused, and its seat stays free")
{
    Rig rig;
    rig.join(); // the match has started
    int calls = 0;
    rig.server->setSeatBrain(1, [&calls](const WorldState&, uint8_t, Tick) mutable {
        ++calls;
        return InputCmd{};
    });
    rig.runToTick(20);
    CHECK(calls == 0);
    CHECK(rig.records[19].occupiedSeats == 1);
    FakeClient& b = rig.join();
    CHECK(b.welcome->seat == 1);
}

TEST_CASE("the clock waits for expectedSeats, and tick 0 holds every seat that is there")
{
    Rig rig(3);
    FakeClient& a = rig.join();
    FakeClient& b = rig.join();
    for (int i = 0; i < 100; ++i) {
        rig.pump();
    }
    CHECK(rig.server->tick() == 0);
    CHECK_FALSE(rig.server->started());
    CHECK(rig.records.empty());
    CHECK(a.packets == 1); // the Welcome, and nothing else
    CHECK(b.packets == 1);

    FakeClient& c = rig.join();
    CHECK(rig.server->started());
    rig.runToTick(40, [&] { a.autoAck = b.autoAck = c.autoAck = true; });
    REQUIRE(rig.records.size() >= 40);
    CHECK(rig.records[0].joinedSeats == 0b111);
    for (size_t t = 1; t < rig.records.size(); ++t) {
        CHECK(rig.records[t].joinedSeats == 0);
    }
    const Snap* first = a.snapAt(0);
    REQUIRE(first != nullptr);
    CHECK(first->full);
    const auto spawns = sim::provingGrounds().spawns;
    for (size_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        const sim::QuantizedKart& k = first->content.state.karts[seat];
        CHECK(k.active == (seat < 3 ? 1 : 0));
        if (seat < 3) {
            CHECK(std::abs(static_cast<float>(k.position[0]) / 1024.0f - spawns[seat].ground.x) < 0.01f);
            CHECK(std::abs(static_cast<float>(k.position[2]) / 1024.0f - spawns[seat].ground.z) < 0.01f);
            CHECK(std::abs(static_cast<float>(k.position[1]) / 1024.0f -
                           (spawns[seat].ground.y + sim::rideHeight(kDefaultHandling))) < 0.01f);
        }
    }
}

TEST_CASE("brains plan ticks 0-11 before tick 0, and the first snapshot holds their inputs")
{
    // M2: one client, one brain seat, expectedSeats 2.
    struct Call {
        Tick plan, worldTick;
        bool seatsThere;
    };
    std::vector<Call> calls;
    Rig rig(2);
    rig.server->setSeatBrain(3, [&calls](const WorldState& w, uint8_t seat, Tick planTick) mutable {
        calls.push_back({planTick, w.tick, w.karts[0].active == 1 && w.karts[seat].active == 1});
        return brainCmd(planTick);
    });
    rig.pump();
    CHECK(calls.empty()); // one seat of two: not started
    CHECK_FALSE(rig.server->started());
    FakeClient& c = rig.join(); // the second seat: tick 0 begins in this pump
    CHECK(c.welcome->seat == 0);
    REQUIRE(calls.size() == 13);
    for (size_t i = 0; i < calls.size(); ++i) {
        CHECK(calls[i].plan == i); // 0-11 before tick 0, then 12 at tick 0, each once
        CHECK(calls[i].worldTick == 0);
        CHECK(calls[i].seatsThere);
    }
    const Snap* snap = c.snapAt(0);
    REQUIRE(snap != nullptr);
    CHECK(snap->full);
    const SnapshotInputs& in = snap->content.inputs;
    CHECK(in.occupiedSeats == 0b1001);
    CHECK(in.appliedAtTick[3].cmd == brainCmd(0));
    CHECK_FALSE(in.appliedAtTick[3].repeated);
    CHECK(in.appliedAtTick[0].repeated);
    CHECK(in.held[3].firstTick == 1);
    REQUIRE(in.held[3].count == 12);
    for (int i = 0; i < 12; ++i) {
        CHECK(in.held[3].cmds[static_cast<size_t>(i)] == brainCmd(static_cast<Tick>(1 + i)));
    }
    // From then on it plans S + 12 at S, from the world at S.
    rig.runToTick(30);
    REQUIRE(calls.size() == 12 + 30);
    for (size_t t = 13; t < calls.size(); ++t) {
        CHECK(calls[t].plan == t);
        CHECK(calls[t].worldTick == t - 12);
    }
}

TEST_CASE("a second of ticks sends 30 snapshots on even ticks and 30 relays on odd ticks")
{
    Rig rig;
    FakeClient& c = rig.join();
    c.autoAck = true;
    const int64_t end = rig.startUs + 999'999;
    while (rig.clock.nowUs() < end) {
        rig.pump(std::min<int64_t>(1000, end - rig.clock.nowUs()));
    }
    CHECK(rig.server->tick() == 60);
    REQUIRE(c.snaps.size() == 30);
    REQUIRE(c.relays.size() == 30);
    for (size_t i = 0; i < 30; ++i) {
        CHECK(c.snaps[i].content.header.tick == 2 * i);
        CHECK(c.relays[i].serverTick == 2 * i + 1);
        CHECK(c.relays[i].runCount == 0); // a lone client has no one to relay, and the relay still goes
    }
    CHECK(c.snaps[0].full);
    CHECK_FALSE(c.snaps[1].full);
    const ClientLinkStats stats = rig.server->linkStats().at(0);
    CHECK(stats.fullSnapshots == 1);
    CHECK(stats.deltaSnapshots == 29);
    CHECK(stats.relays == 30);
    CHECK(stats.skippedSnapshots == 0);
}

TEST_CASE("inputs are applied exactly as tagged, and a missing tick repeats the levels")
{
    Rig rig;
    FakeClient& c = rig.join();
    c.sendUp(runFor(10, 12));
    c.sendUp(runFor(14, 20));         // tick 13 never comes
    c.sendUp(runOf(15, {cmd(1, 2)})); // a second value for tick 15: the first one stands, as on the client
    rig.runToTick(31);
    for (Tick t = 0; t < 10; ++t) {
        CHECK(rig.records[t].applied[0].repeated);
        CHECK(rig.records[t].applied[0].cmd == InputCmd{});
    }
    for (Tick t = 10; t <= 20; ++t) {
        const AppliedInput& a = rig.records[t].applied[0];
        if (t == 13) {
            CHECK(a.repeated);
            // Tick 12 pressed fire: the repeat keeps the level and drops the edge.
            CHECK(a.cmd.steer == cmdFor(12).steer);
            CHECK(a.cmd.throttle == cmdFor(12).throttle);
            CHECK(a.cmd.buttons == sim::kFireHeld);
            CHECK(a.cmd.charge == 0);
        } else {
            CHECK_FALSE(a.repeated);
            CHECK(a.cmd == cmdFor(t));
        }
    }
    CHECK(rig.records[21].applied[0].repeated);
    CHECK(rig.records[21].applied[0].cmd == sim::levelsOnly(cmdFor(20)));
    CHECK(rig.records[10].occupiedSeats == 1);
}

TEST_CASE("a late press lands on the next tick, once, however many copies arrive")
{
    Rig rig;
    FakeClient& c = rig.join();
    rig.runToTick(31); // ticks 0-30 have run, and tick 28's press never came
    c.sendUp(runOf(28, {cmdFor(28)}));
    rig.runToTick(33);
    c.sendUp(runOf(28, {cmdFor(28)})); // a redundant copy
    rig.runToTick(40);
    CHECK(cmdFor(28).buttons == (sim::kFireHeld | sim::kFirePressed));
    CHECK((rig.records[31].applied[0].cmd.buttons & sim::kFirePressed) != 0);
    for (Tick t = 32; t < 40; ++t) {
        CHECK((rig.records[t].applied[0].cmd.buttons & sim::kFirePressed) == 0);
    }
}

TEST_CASE("a snapshot holds the inputs the server has for the ticks after it, players' and brains'")
{
    Rig rig(2);
    rig.server->setSeatBrain(1, [](const WorldState&, uint8_t, Tick t) mutable { return brainCmd(t); });
    FakeClient& c = rig.join();
    c.autoAck = true;
    c.clockMs = 0x1234;
    rig.runToTick(40, [&] { c.driveAhead(rig.server->tick(), 5, cmdFor); });
    int checked = 0;
    for (const Snap& s : c.snaps) {
        const Tick tick = s.content.header.tick;
        if (tick < 10) {
            continue;
        }
        ++checked;
        const InputRun& mine = s.content.inputs.held[0];
        REQUIRE(mine.count == 5);
        CHECK(mine.firstTick == tick + 1);
        const InputRun& bot = s.content.inputs.held[1];
        REQUIRE(bot.count == 12);
        for (int i = 0; i < 5; ++i) {
            CHECK(mine.cmds[static_cast<size_t>(i)] == cmdFor(tick + 1 + static_cast<Tick>(i)));
        }
        for (int i = 0; i < 12; ++i) {
            CHECK(bot.cmds[static_cast<size_t>(i)] == brainCmd(tick + 1 + static_cast<Tick>(i)));
        }
        // What the client sent is acknowledged: the newest held input, 5 ahead.
        CHECK(s.content.header.ackedInputTick == tick + 5);
        CHECK(s.content.header.inputLead == 5);
        CHECK(s.content.header.echoTimeMs == 0x1234); // contract item 10: the newest InputUp's timeMs
    }
    CHECK(checked >= 14);
}

TEST_CASE("the lead is the minimum over the last 30 ticks, unknown when there were none, and saturates")
{
    Rig rig(1);
    FakeClient& c = rig.join();
    SUBCASE("a client 2 ticks early reports 2, and 30 silent ticks later nothing")
    {
        c.autoAck = true;
        rig.runToTick(21, [&] { c.driveAhead(rig.server->tick(), 2, cmdFor); });
        c.autoAck = false; // the last ack is of snapshot 20, and the last lead sample was taken on tick 20
        rig.runToTick(41);
        CHECK(rig.server->linkStats().at(0).lastLead == 2);
        rig.runToTick(66);
        CHECK(c.snap(0).content.header.inputLead == kLeadUnknown); // nothing was sampled yet
        CHECK(c.snap(40).content.header.inputLead == 2);
        CHECK(c.snap(56).content.header.inputLead == kLeadUnknown);
        CHECK(rig.server->linkStats().at(0).lastLead == kLeadUnknown);
    }
    SUBCASE("a run 200 ticks late is -127")
    {
        // No acks, so full sets go out on every 18th tick (R19: every 283.3 ms, before the first ack), 288 among them:
        // a seat that has sampled nothing before.
        rig.runToTick(288);
        c.sendUp(runFor(76, 87)); // the newest is 87: 201 behind the next tick
        rig.runToTick(289);
        CHECK(c.snap(288).content.header.inputLead == -127);
        CHECK(c.snap(288).content.header.ackedInputTick == std::nullopt); // every one was too old to take
        CHECK(rig.server->linkStats().at(0).droppedInputs == 12);
    }
}

TEST_CASE("the newest held input is acknowledged only when it is within 127 ticks of the snapshot")
{
    Rig rig(2);
    FakeClient& a = rig.join(); // no acks, so full sets on every 18th tick (R19): 0, 18, ..., 180, ..., 252
    FakeClient& b = rig.join();
    rig.runToTick(40);
    a.sendUp(runFor(50, 53));
    b.sendUp(runFor(49, 52));
    rig.runToTick(253);
    CHECK(a.snap(0).content.header.ackedInputTick == std::nullopt); // nothing yet: newestReceived() is 0
    CHECK(a.snap(72).content.header.ackedInputTick == 53u);
    CHECK(a.snap(180).content.header.ackedInputTick == 53u);          // S - 127: the last the wire holds
    CHECK(b.snap(180).content.header.ackedInputTick == std::nullopt); // S - 128 is its "none"
    CHECK(a.snap(252).content.header.ackedInputTick == std::nullopt);
}

TEST_CASE("the decoded state of every snapshot is the server's state at that tick: quantised once")
{
    Rig rig(2);
    rig.server->setSeatBrain(1, [d = sim::mixedDriverFor(1, sim::Site::Open)](
                                    const WorldState& w, uint8_t seat, Tick t) mutable { return d.think(w, seat, t); });
    FakeClient& c = rig.join();
    c.autoAck = true;
    const auto drive = [&] {
        c.driveAhead(rig.server->tick(), 3, [](Tick t) { return cmd(static_cast<int>((t / 10) % 3) * 60 - 60, 127); });
    };
    rig.runToTick(10, drive);
    // At yaw 90 degrees quantising twice changes the kart's code (Quantization.hpp): a server that quantised the state
    // again after it had quantised it would send a snapshot that its own state is not.
    sim::placeAtSpawn(liveState(*rig.server).karts[1], sim::HandlingDef{},
                      sim::SpawnPoint{sim::provingGrounds().spawns[1].ground, core::kHalfPi});
    {
        const sim::QuantizedWorld once = sim::quantize(rig.server->state());
        WorldState back;
        sim::dequantize(once, back);
        REQUIRE(sim::quantize(back).karts[1].orientation != once.karts[1].orientation);
    }
    rig.runToTick(120, drive);
    REQUIRE(c.snaps.size() >= 55);
    for (const Snap& s : c.snaps) {
        WorldState w;
        sim::dequantize(s.content.state, w);
        const Tick tick = s.content.header.tick;
        REQUIRE(tick < rig.records.size());
        CHECK(rig.records[tick].hashAtTick != 0);
        CHECK(sim::hashWorld(w) == rig.records[tick].hashAtTick);
    }
    // Not vacuous: kart 0 is active, and has driven away from its spawn along its heading.
    const sim::QuantizedKart& k = c.snaps.back().content.state.karts[0];
    const sim::SpawnPoint spawn = sim::provingGrounds().spawns[0];
    CHECK(k.active == 1);
    const float dx = static_cast<float>(k.position[0]) / 1024.0f - spawn.ground.x;
    const float dz = static_cast<float>(k.position[2]) / 1024.0f - spawn.ground.z;
    CHECK(dx * std::sin(spawn.yawRad) + dz * std::cos(spawn.yawRad) > 1.0f);
    CHECK(rig.records[119].hashAtTick != rig.records[1].hashAtTick);
}

TEST_CASE("after a one-second clock jump each pump runs at most 8 ticks, and the observer sees every tick once")
{
    Rig rig;
    rig.join();
    CHECK(rig.server->tick() == 1);
    rig.clock.advanceUs(1'000'000);
    Tick before = rig.server->tick();
    int pumps = 0;
    while (rig.server->tick() < 61 && pumps < 20) {
        rig.server->pump();
        ++pumps;
        CHECK(rig.server->tick() - before <= 8);
        before = rig.server->tick();
    }
    CHECK(pumps == 8); // 60 more ticks: seven full pumps and one of four
    CHECK(rig.server->tick() == 61);
    REQUIRE(rig.records.size() == 61);
    for (size_t t = 0; t < rig.records.size(); ++t) {
        CHECK(rig.records[t].tick == t);
    }
    rig.server->pump(); // nothing more is due until the clock moves
    CHECK(rig.server->tick() == 61);
}

TEST_CASE("a hostile peer's inputs and packets are dropped and counted, and no other seat is affected")
{
    Rig rig(2);
    FakeClient& honest = rig.join();
    FakeClient& hostile = rig.join();
    honest.sendUp(runFor(10, 20));
    rig.runToTick(3);
    hostile.sendUp(runFor(100, 111)); // 97 ticks ahead
    hostile.sendUp(runOf(4'000'000'000u, {cmdFor(1), cmdFor(2), cmdFor(3)}));
    std::array<uint8_t, kMaxPacketPayload> good{};
    InputUpMsg up;
    up.inputs = runFor(5, 8);
    const size_t goodSize = encode(up, good);
    REQUIRE(goodSize > 0);
    const auto bytes = [&](size_t n) { return std::span<const uint8_t>(good).first(n); };
    std::vector<uint8_t> trailing(bytes(goodSize).begin(), bytes(goodSize).end());
    trailing.push_back(0);
    const std::array<uint8_t, 4> snapshotType = {static_cast<uint8_t>(MessageType::Snapshot), 0, 0, 0};
    hostile.send(Channel::Inputs, bytes(goodSize - 1)); // truncated
    hostile.send(Channel::Inputs, trailing);            // a byte too many
    hostile.send(Channel::Inputs, bytes(5));            // a header that is not all there
    hostile.send(Channel::Inputs, bytes(1));            // the type byte alone
    hostile.send(Channel::Reliable, bytes(goodSize));   // an InputUp on the wrong channel
    hostile.send(Channel::Snapshots, snapshotType);     // a client sending the server's message
    rig.runToTick(4);
    ClientLinkStats stats = rig.server->linkStats().at(1);
    CHECK(stats.droppedInputs == 15); // 12 + 3
    CHECK(stats.malformedPackets == 6);
    // Bit flips of a valid packet: whatever they decode to goes to the hostile seat only.
    core::Rng rng(7, 1);
    for (int i = 0; i < 300; ++i) {
        std::array<uint8_t, kMaxPacketPayload> flipped = good;
        const uint32_t bit = rng.nextBelow(static_cast<uint32_t>(goodSize * 8));
        flipped[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
        hostile.send(Channel::Inputs, std::span<const uint8_t>(flipped).first(goodSize));
    }
    rig.runToTick(30);
    for (Tick t = 10; t <= 20; ++t) {
        CHECK(rig.records[t].applied[0].cmd == cmdFor(t));
        CHECK_FALSE(rig.records[t].applied[0].repeated);
    }
    stats = rig.server->linkStats().at(0);
    CHECK(stats.droppedInputs == 0);
    CHECK(stats.malformedPackets == 0);
    CHECK(rig.server->ownerThreadViolations() == 0);
}

TEST_CASE("a disconnected client's outbox is cleared, and stays empty while the match runs")
{
    Rig rig(2);
    rig.server->setSeatBrain(1, [d = sim::mixedDriverFor(1, sim::Site::Open, 2)](
                                    const WorldState& w, uint8_t seat, Tick t) mutable { return d.think(w, seat, t); });
    FakeClient& c = rig.join(); // never acks, so its events stay pending
    rig.runToTick(40);
    CHECK(rig.server->linkStats().at(0).pendingEvents > 0);
    c.end->disconnect(0);
    rig.runToTick(41);
    CHECK(rig.server->linkStats().at(0).pendingEvents == 0);
    CHECK(rig.server->linkStats().at(0).pendingEventsHighWater > 0); // the counters survive the clear
    const size_t made = rig.events.size();
    rig.runToTick(140);
    CHECK(rig.events.size() > made); // the brain keeps firing: there are events to feed it
    CHECK(rig.server->linkStats().at(0).pendingEvents == 0);
    const int packets = c.packets;
    TransportEvent more;
    while (c.end->poll(more)) {
    }
    CHECK(c.packets == packets);
    CHECK(rig.server->ownerThreadViolations() == 0);
}

TEST_CASE("scripted brains in every seat keep the karts together, and the match is deterministic")
{
#ifdef KR_SANITIZE
    constexpr Tick kTicks = 240; // the sanitizer build is Debug, Jolt included
#else
    constexpr Tick kTicks = 600;
#endif
    const auto run = [](std::vector<uint64_t>& hashes, std::array<float, sim::kMaxKarts>& topSpeed, float& farthest) {
        Rig rig(8);
        for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
            rig.server->setSeatBrain(seat,
                                     [d = sim::mixedDriverFor(seat, sim::Site::Open, 15)](
                                         const WorldState& w, uint8_t s, Tick t) mutable { return d.think(w, s, t); });
        }
        topSpeed.fill(0.0f);
        farthest = 0.0f;
        while (rig.server->tick() < kTicks) {
            rig.pump();
            for (size_t k = 0; k < sim::kMaxKarts; ++k) {
                const sim::KartState& kart = rig.server->state().karts[k];
                topSpeed[k] = std::max(topSpeed[k], core::length(kart.velocity));
                const core::Vec3 off = kart.position - sim::proving::kOpenSiteCentre;
                farthest = std::max(farthest, std::sqrt(off.x * off.x + off.z * off.z));
            }
        }
        for (const ServerTickRecord& r : rig.records) {
            hashes.push_back(r.hashAtTick);
        }
        CHECK(rig.server->ownerThreadViolations() == 0);
        CHECK(rig.server->eventsDroppedInStep() == 0);
        for (const sim::KartState& kart : rig.server->state().karts) {
            CHECK(kart.active == 1);
        }
    };
    std::vector<uint64_t> first, second;
    std::array<float, sim::kMaxKarts> topSpeed{};
    float farthest = 0.0f;
    run(first, topSpeed, farthest);
    CHECK(farthest <= 50.0f); // the brain reacts 12 ticks late: Open reaches about 36 m
    for (const float v : topSpeed) {
        CHECK(v > 1.0f);
    }
    run(second, topSpeed, farthest);
    CHECK(first == second);
}

TEST_CASE("a server thread on a ManualClock runs every tick once, and its figures are readable after stop()")
{
    ManualClock clock;
    LoopbackHub hub(clock);
    const std::unique_ptr<Transport> serverEnd = hub.listen();
    const std::unique_ptr<Transport> clientEnd = hub.connect();
    std::vector<Tick> ticks;
    std::vector<uint64_t> hashes;
    {
        MatchConfig cfg;
        cfg.expectedSeats = 1;
        MatchServerThread thread(cfg, *serverEnd, clock);
        thread.setSeatBrain(0, [](const WorldState&, uint8_t, Tick t) mutable { return brainCmd(t); });
        thread.setTickObserver([&](const ServerTickRecord& r, std::span<const SimEvent>) {
            ticks.push_back(r.tick);
            hashes.push_back(r.hashAtTick);
        });
        thread.start();
        thread.start(); // already running
        const auto waitFor = [](auto&& done) {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
            while (!done() && std::chrono::steady_clock::now() < deadline) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            return done();
        };
        REQUIRE(waitFor([&] { return thread.tick() >= 1; })); // the match starts at the first pump, at clock time 0
        // A client joins the running match: a link to read the figures of after the stop.
        std::array<uint8_t, kMaxPacketPayload> bytes{};
        Hello hello;
        hello.buildFingerprint = core::kBuildFingerprint;
        REQUIRE(clientEnd->send(0, Channel::Reliable, std::span<const uint8_t>(bytes).first(encode(hello, bytes))));
        bool welcomed = false;
        REQUIRE(waitFor([&] {
            TransportEvent event;
            while (clientEnd->poll(event)) {
                welcomed = welcomed || (event.type == TransportEventType::Received &&
                                        peekType(event.packet.view()) == MessageType::Welcome);
            }
            return welcomed;
        }));
        clock.advanceUs(999'999);
        REQUIRE(waitFor([&] { return thread.tick() >= 60; }));
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        CHECK(thread.tick() == 60); // nothing is due until the clock moves
        thread.stop();
        thread.stop();  // idempotent
        thread.start(); // once only: a restart would be a server with no brains and a tick() starting over
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        CHECK(thread.tick() == 60);
        thread.stop();
        CHECK(thread.ownerThreadViolations() == 0);
        CHECK(thread.eventsDroppedInStep() == 0);
        const std::vector<ClientLinkStats> stats = thread.linkStats();
        REQUIRE(stats.size() == 1);
        CHECK(stats[0].seat == 1); // seat 0 is the brain's
        CHECK(stats[0].relays == 30);
        CHECK(stats[0].fullSnapshots == 1); // the client never acks
        CHECK(stats[0].skippedSnapshots == 28);
    }
    REQUIRE(ticks.size() == 60);
    for (size_t t = 0; t < ticks.size(); ++t) {
        CHECK(ticks[t] == t);
    }
    // The same match pumped on this thread (the client joins after tick 0 here too) has the same hashes.
    Rig rig(1);
    rig.server->setSeatBrain(0, [](const WorldState&, uint8_t, Tick t) mutable { return brainCmd(t); });
    rig.pump();
    rig.join();
    rig.runToTick(60);
    REQUIRE(rig.records.size() == 60);
    for (size_t t = 0; t < 60; ++t) {
        CHECK(hashes[t] == rig.records[t].hashAtTick);
    }
}

// M5 D4 (Task 4). Without reservations, M1's lowest-free-seat rule is the first case of this file, unchanged.
TEST_CASE("a reserved seat takes its peer's Hello, and a peer with no reservation gets Reject MatchFull")
{
    Rig rig(2);
    FakeClient& a = rig.add();                  // peer 1
    FakeClient& b = rig.add();                  // peer 2
    FakeClient& c = rig.add();                  // peer 3
    CHECK_FALSE(rig.server->reserveSeat(8, 1)); // out of range
    REQUIRE(rig.server->reserveSeat(5, 2));
    REQUIRE(rig.server->reserveSeat(3, 1));
    CHECK_FALSE(rig.server->reserveSeat(5, 3)); // already held for peer 2
    c.hello();
    rig.pump();
    CHECK_FALSE(c.welcome.has_value());
    CHECK(c.reject == RejectReason::MatchFull); // seat 0 is free, but this match takes only its members
    b.hello();
    rig.pump();
    REQUIRE(b.welcome.has_value());
    CHECK(b.welcome->seat == 5);
    CHECK_FALSE(rig.server->reserveSeat(5, 1)); // occupied
    a.hello();
    rig.pump();
    REQUIRE(a.welcome.has_value());
    CHECK(a.welcome->seat == 3);
    CHECK(rig.server->started());
    CHECK_FALSE(rig.server->reserveSeat(0, 3)); // after the start
    CHECK(rig.records.front().occupiedSeats == ((1u << 3) | (1u << 5)));
}

TEST_CASE("setSeatBrain takes a reserved seat whose peer has not said Hello, and that peer's late Hello is refused")
{
    Rig rig(2);
    FakeClient& a = rig.add(); // peer 1
    FakeClient& b = rig.add(); // peer 2
    REQUIRE(rig.server->reserveSeat(0, 1));
    REQUIRE(rig.server->reserveSeat(1, 2));
    a.hello();
    rig.pump();
    REQUIRE(a.welcome.has_value());
    CHECK_FALSE(rig.server->started());
    rig.server->setSeatBrain(1, [](const WorldState&, uint8_t, Tick t) mutable { return brainCmd(t); });
    rig.pump();
    CHECK(rig.server->started());
    b.hello();
    rig.pump();
    CHECK_FALSE(b.welcome.has_value());
    CHECK(b.reject == RejectReason::MatchFull);
    CHECK(rig.server->linkStats().size() == 1);
}
} // TEST_SUITE("net/server")
