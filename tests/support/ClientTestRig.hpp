// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the PredictedClient tests share (Task 21): a scripted fake server and the rig that joins it to a real client
// over a loopback link in virtual time. The server is real where it matters: the Simulation at 60 Hz, a SeatInputBuffer
// for the client's seat, the snapshot codec (deltas against the client's ack while that snapshot is still in its ring
// of kBaselineRing, full parts at most once a second otherwise, as Task 20's server does) and relays on odd ticks.
// Knobs bend what it says. Seat 3 is the client's; seats 0 and 4 are other players, whose inputs the server forwards 12
// ticks ahead unless a case hides them.
//
// No TEST_CASE lives here (each ctest test runs one file's cases), and every function is inline so that any test file
// can include it.
#pragma once

#include "core/MathUtil.hpp"
#include "net/Clock.hpp"
#include "net/client/PredictedClient.hpp"
#include "net/model/InputPipeline.hpp"
#include "net/model/SnapshotCodec.hpp"
#include "net/model/Wire.hpp"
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
#include "support/SnapshotTestPackets.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace kr::test::client {

using kr::sim::EventKind;
using kr::sim::InputCmd;
using kr::sim::SimEvent;
using kr::sim::Tick;
using kr::sim::WorldState;

inline constexpr uint8_t kSeat = 3;               // the client's
inline constexpr uint8_t kOccupied = 0b0001'1001; // seats 0, 3 and 4
inline constexpr int64_t kMs = 1000;
inline constexpr Tick kFullSetIntervalTicks = 60; // at most one full set a second

using InputFn = std::function<InputCmd(Tick)>;
using OthersFn = std::function<InputCmd(uint8_t, Tick)>;

// A fire tap: Held | Pressed on `phase`, Released (charge 1) on the next tick, every `every` ticks.
inline InputCmd drive(uint8_t seat, Tick t, Tick every = 0, Tick phase = 0)
{
    InputCmd c;
    c.throttle = 127;
    c.steer =
        static_cast<int8_t>((static_cast<int>(((t + 39) / 40 + seat) % 5) - 2) * 40); // changes on ticks 1, 41, 81
    if (every != 0 && t % every == phase) {
        c.buttons = kr::sim::kFireHeld | kr::sim::kFirePressed;
    } else if (every != 0 && t % every == phase + 1) {
        c.buttons = kr::sim::kFireReleased;
        c.charge = 1;
    }
    return c;
}

inline InputCmd ownInput(Tick t)
{
    return drive(kSeat, t, 15, 3);
}

inline InputCmd othersInput(uint8_t seat, Tick t)
{
    return seat == 4 ? drive(seat, t, 24, 20) : drive(seat, t, 30, 7);
}

// Where a seat starts: the arena's spawn, except that seats 3 and 4 face exactly +-90 degrees, where a kart's rotation
// is a tie of its two largest components and a second quantisation changes its code (Quantization.hpp): a client that
// ever quantises a restored state shows it at once.
inline kr::sim::SpawnPoint spawnOf(uint8_t seat)
{
    kr::sim::SpawnPoint spawn = provingGroundsWorld()->spawns()[seat];
    spawn.yawRad = seat == kSeat ? kr::core::kHalfPi : (seat == 4 ? -kr::core::kHalfPi : spawn.yawRad);
    return spawn;
}

inline void placeKarts(kr::sim::Simulation& sim)
{
    for (uint8_t seat = 0; seat < kr::sim::kMaxKarts; ++seat) {
        if (((kOccupied >> seat) & 1) != 0) {
            kr::sim::placeAtSpawn(sim.state().karts[seat], sim.handling(), spawnOf(seat));
        }
    }
}

// The world a client that knew every input would have at the start of tick `to`: the server's simulation, alone. The
// server applied nothing for the client's seat before `ownFrom`, so those ticks repeat zero.
inline uint64_t referenceHash(Tick to, const InputFn& own, const OthersFn& others, Tick ownFrom = 0)
{
    kr::sim::Simulation ref(provingGroundsWorld(), kr::sim::HandlingDef{}, 1);
    placeKarts(ref);
    kr::sim::EventBuffer events;
    for (Tick t = 0; t < to; ++t) {
        std::array<InputCmd, kr::sim::kMaxKarts> inputs{};
        for (uint8_t seat = 0; seat < kr::sim::kMaxKarts; ++seat) {
            if (((kOccupied >> seat) & 1) != 0) {
                inputs[seat] =
                    seat == kSeat ? (t >= ownFrom ? kr::net::canonicalInput(own(t)) : InputCmd{}) : others(seat, t);
            }
        }
        events.clear();
        ref.advance(inputs, events);
    }
    return kr::sim::hashWorld(ref.state());
}

// The server of one client. It runs the real simulation at 60 Hz on the shared clock, applies the client's inputs with
// the real SeatInputBuffer, and sends the real snapshots (deltas against the client's ack, full parts otherwise) on
// even ticks and relays on odd ones. The knobs bend what it says.
class FakeServer {
  public:
    FakeServer(const kr::net::Clock& clock, std::unique_ptr<kr::net::Transport> end)
        : clock_(clock), end_(std::move(end)), sim_(provingGroundsWorld(), kr::sim::HandlingDef{}, 1)
    {
        placeKarts(sim_);
    }

    OthersFn others = othersInput;
    std::function<int8_t(Tick, int8_t)> lead;        // the lead a snapshot at S reports, given the measured one
    std::function<uint16_t(int64_t, uint16_t)> echo; // the echo, given the time and the newest timeMs received
    std::function<bool(Tick)> ignoreOwn;             // an own input tick that never reaches the server
    std::function<void(WorldState&, Tick)> tamper;   // changes the world before the tick is quantised
    struct Hidden {                                  // seat's inputs from `from` on are told only at `revealAt`
        uint8_t seat;
        Tick from, revealAt;
    };
    std::optional<Hidden> hidden;
    bool recordInputUps = false;
    int64_t welcomeSkewUs =
        0;                 // the Welcome echoes the Hello's time this much earlier: a first RTT sample that is wrong
    bool noAck = false;    // a snapshot never says which of the client's inputs the server holds
    int forwardAhead = 12; // how many ticks ahead of its own the server tells the client the other seats' inputs

    std::vector<kr::net::InputUpMsg> inputUps; // when recordInputUps
    uint32_t inputUpCount = 0;
    std::map<Tick, uint64_t> hashAt;             // the server's world at the start of each tick it ran
    std::vector<std::vector<uint8_t>> firstFull; // the parts of the first full snapshot sent
    uint32_t skipped = 0;                        // even ticks with no usable baseline inside the full-set interval

    [[nodiscard]] Tick tick() const { return sim_.state().tick; }
    void pause()
    {
        pausedAt_ = clock_.nowUs();
        paused_ = true;
    }
    void resume()
    {
        startUs_ += clock_.nowUs() - pausedAt_; // the ticks it would have run are not run: it was never behind
        paused_ = false;
    }
    bool sendRaw(kr::net::Channel channel, std::span<const uint8_t> bytes) { return end_->send(peer_, channel, bytes); }

    void pump()
    {
        if (paused_) {
            return;
        }
        const int64_t now = clock_.nowUs();
        kr::net::TransportEvent event;
        while (end_->poll(event)) {
            if (event.type != kr::net::TransportEventType::Received) {
                continue;
            }
            const std::optional<kr::net::MessageType> type = kr::net::peekType(event.packet.view());
            if (type == kr::net::MessageType::Hello && !started_) {
                onHello(event.packet, now);
            } else if (type == kr::net::MessageType::InputUp) {
                onInputUp(event.packet.view());
            }
        }
        for (int run = 0; started_ && run < 8 && dueUs(tick()) <= now; ++run) {
            runTick(now);
        }
    }

  private:
    [[nodiscard]] int64_t dueUs(Tick t) const { return startUs_ + int64_t{t} * 1'000'000 / kr::sim::kTickHz; }

    // The newest tick of `seat` the server tells the client about as of `reference` (a snapshot's or a relay's tick).
    [[nodiscard]] int64_t knownThrough(uint8_t seat, Tick reference) const
    {
        if (hidden && hidden->seat == seat && reference < hidden->revealAt) {
            return int64_t{hidden->from} - 1;
        }
        return int64_t{reference} + forwardAhead;
    }

    void onHello(const kr::net::Packet& packet, int64_t now)
    {
        kr::net::Hello hello;
        REQUIRE(decode(packet.view(), hello));
        peer_ = packet.peer;
        started_ = true;
        startUs_ = now;
        kr::net::Welcome welcome;
        welcome.seat = kSeat;
        welcome.serverTick = tick();
        welcome.matchSeed = 1;
        welcome.echoClientTimeUs = hello.clientTimeUs - static_cast<uint32_t>(welcomeSkewUs);
        std::array<uint8_t, kr::net::kMaxPacketPayload> buffer{};
        const size_t size = encode(welcome, buffer);
        REQUIRE(end_->send(peer_, kr::net::Channel::Reliable, std::span<const uint8_t>(buffer).first(size)));
    }

    void onInputUp(std::span<const uint8_t> bytes)
    {
        kr::net::InputUpMsg msg;
        if (!decode(bytes, msg)) {
            return;
        }
        ++inputUpCount;
        if (recordInputUps) {
            inputUps.push_back(msg);
        }
        lastTimeMs_ = msg.timeMs;
        if (msg.ackedSnapshot) {
            ack_ = ack_ ? std::max(*ack_, *msg.ackedSnapshot) : *msg.ackedSnapshot;
        }
        // The ticks that never arrive are left out, as contiguous runs.
        int begin = 0;
        for (int i = 0; i <= msg.inputs.count; ++i) {
            const bool cut = i == msg.inputs.count || (ignoreOwn && ignoreOwn(msg.inputs.firstTick + Tick(i)));
            if (!cut) {
                continue;
            }
            if (i > begin) {
                kr::net::InputRun part;
                part.firstTick = msg.inputs.firstTick + Tick(begin);
                part.count = i - begin;
                std::copy_n(msg.inputs.cmds.begin() + begin, part.count, part.cmds.begin());
                own_.receive(part, tick());
            }
            begin = i + 1;
        }
    }

    void runTick(int64_t now)
    {
        const Tick t = tick();
        if (tamper) {
            tamper(sim_.state(), t);
        }
        const kr::net::AppliedInput applied = own_.take(t);
        std::array<InputCmd, kr::sim::kMaxKarts> inputs{};
        for (uint8_t seat = 0; seat < kr::sim::kMaxKarts; ++seat) {
            if (((kOccupied >> seat) & 1) != 0) {
                inputs[seat] = seat == kSeat ? applied.cmd : others(seat, t);
            }
        }
        if (t % kr::sim::kQuantizeEveryTicks == 0) {
            const kr::sim::QuantizedWorld q = sim_.quantizeNow();
            hashAt[t] = kr::sim::hashWorld(sim_.state());
            sendSnapshot(t, q, inputs, applied.repeated, now);
        } else {
            hashAt[t] = kr::sim::hashWorld(sim_.state());
            sendRelay(t);
        }
        events_.clear();
        sim_.advance(inputs, events_);
        for (const SimEvent& e : events_.view()) {
            eventLog_.push_back(e);
        }
    }

    void sendSnapshot(Tick s, const kr::sim::QuantizedWorld& q, const std::array<InputCmd, kr::sim::kMaxKarts>& applied,
                      bool repeated, int64_t now)
    {
        kr::net::SnapshotContent c;
        c.header.tick = s;
        const int8_t measured = own_.leadTicks();
        c.header.inputLead = lead ? lead(s, measured) : measured;
        const Tick newest = own_.newestReceived();
        if (!noAck && newest != 0 && newest + 127 >= s && newest <= s + 127) {
            c.header.ackedInputTick = newest;
        }
        c.header.echoTimeMs = echo ? echo(now, lastTimeMs_) : lastTimeMs_;
        c.state = q;
        c.inputs.occupiedSeats = kOccupied;
        for (uint8_t seat = 0; seat < kr::sim::kMaxKarts; ++seat) {
            if (((kOccupied >> seat) & 1) == 0) {
                continue;
            }
            c.inputs.appliedAtTick[seat] = kr::net::AppliedInput{applied[seat], seat == kSeat && repeated};
            kr::net::InputRun& held = c.inputs.held[seat];
            if (seat == kSeat) {
                held = own_.heldAfter(s);
                continue;
            }
            held.firstTick = s + 1;
            for (int k = 0; k < kr::net::kMaxInputsPerPacket && int64_t{s} + 1 + k <= knownThrough(seat, s); ++k) {
                held.cmds[static_cast<size_t>(held.count++)] = others(seat, s + 1 + Tick(k));
            }
        }
        // Every event of the last 8 ticks, whether or not it was sent before: the ledger must tolerate the repeats.
        for (auto it = eventLog_.rbegin(); it != eventLog_.rend() && it->tick + 8 >= s; ++it) {
            if (it->tick < s && c.eventCount < kr::net::kMaxEventsPerSnapshot) {
                c.events[static_cast<size_t>(c.eventCount++)] = *it;
            }
        }

        // Task 20's baseline rule: a delta only while the client's ack is still in the server's ring of kBaselineRing
        // snapshots; otherwise full parts, at most one set a second, and nothing on the even ticks in between.
        bool sent = false;
        const auto base = ack_ ? baselines_.find(*ack_) : baselines_.end();
        const bool usable =
            base != baselines_.end() && s > base->first && (s - base->first) % 2 == 0 && s - base->first <= 126;
        if (usable) {
            std::array<uint8_t, kr::net::kMaxPacketPayload> buffer{};
            const kr::net::DeltaEncodeResult result = kr::net::encodeDeltaSnapshot(c, base->second, buffer);
            if (result.fits) {
                sent =
                    end_->send(peer_, kr::net::Channel::Snapshots, std::span<const uint8_t>(buffer).first(result.size));
            }
        }
        const bool fullDue = !lastFull_ || s - *lastFull_ >= kFullSetIntervalTicks;
        if (!sent && (usable || fullDue)) { // an oversize delta goes as full parts whatever the rule says
            kr::net::SnapshotParts parts;
            REQUIRE(kr::net::encodeFullSnapshot(c, parts));
            for (int i = 0; i < parts.count; ++i) {
                const std::span<const uint8_t> bytes = snapshot::part(parts, i);
                REQUIRE(end_->send(peer_, kr::net::Channel::Snapshots, bytes));
                if (firstFull.size() < static_cast<size_t>(parts.count)) {
                    firstFull.emplace_back(bytes.begin(), bytes.end());
                }
            }
            lastFull_ = s;
            sent = true;
        }
        skipped += sent ? 0 : 1;
        baselines_[s] = q;
        while (baselines_.size() > static_cast<size_t>(kr::net::kBaselineRing)) {
            baselines_.erase(baselines_.begin());
        }
    }

    void sendRelay(Tick t)
    {
        kr::net::InputRelayMsg msg;
        msg.serverTick = t;
        for (uint8_t seat = 0; seat < kr::sim::kMaxKarts; ++seat) {
            if (seat == kSeat || ((kOccupied >> seat) & 1) == 0) {
                continue;
            }
            const int64_t through = std::min<int64_t>(int64_t{t} + forwardAhead, knownThrough(seat, t));
            const int64_t first = std::max<int64_t>({relayedThrough_[seat] + 1, through - 3, 0});
            if (first > through) {
                continue;
            }
            kr::net::RelayRun& run = msg.runs[static_cast<size_t>(msg.runCount++)];
            run.seat = seat;
            run.inputs.firstTick = static_cast<Tick>(first);
            run.inputs.count = static_cast<int>(through - first + 1);
            for (int k = 0; k < run.inputs.count; ++k) {
                run.inputs.cmds[static_cast<size_t>(k)] = others(seat, run.inputs.firstTick + Tick(k));
            }
            relayedThrough_[seat] = through;
        }
        std::array<uint8_t, kr::net::kMaxPacketPayload> buffer{};
        const size_t size = encode(msg, buffer);
        REQUIRE(size > 0);
        REQUIRE(end_->send(peer_, kr::net::Channel::Inputs, std::span<const uint8_t>(buffer).first(size)));
    }

    const kr::net::Clock& clock_;
    std::unique_ptr<kr::net::Transport> end_;
    kr::sim::Simulation sim_;
    kr::sim::EventBuffer events_;
    kr::net::SeatInputBuffer own_;
    std::vector<SimEvent> eventLog_;
    std::map<Tick, kr::sim::QuantizedWorld> baselines_;
    std::optional<Tick> ack_;
    std::optional<Tick> lastFull_;
    std::array<int64_t, kr::sim::kMaxKarts> relayedThrough_{-1, -1, -1, -1, -1, -1, -1, -1};
    kr::net::PeerId peer_ = 0;
    bool started_ = false, paused_ = false;
    int64_t startUs_ = 0, pausedAt_ = 0;
    uint16_t lastTimeMs_ = 0;
};

inline kr::net::LinkConditions linkOf(uint32_t latencyUs, uint64_t seed)
{
    kr::net::LinkConditions c;
    c.latencyUs = latencyUs;
    c.seed = seed;
    return c;
}

// A client, a fake server and the link between them, in virtual time, with everything the client reports collected.
struct Rig {
    kr::net::ManualClock clock;
    kr::net::LoopbackHub hub{clock};
    std::unique_ptr<kr::net::Transport> serverEnd = hub.listen();
    std::unique_ptr<kr::net::Transport> clientEnd;
    FakeServer server;
    std::vector<Tick> sampled;                  // the ticks the local input source was asked for
    std::vector<kr::net::LedgerAction> actions; // everything the ledger decided, in order
    std::vector<int> actionPump;                // the pump (1 ms each) in which each action was decided
    int pumps = 0;
    std::vector<kr::net::ReconcileRecord> reconciles;
    std::vector<kr::net::TickLogEntry> tickLog;
    kr::net::PredictedClient client;

    // 40 ms each way (80 ms RTT) by default; latencyUs 0 makes the link instant.
    explicit Rig(uint32_t latencyUs = 40'000, InputFn own = ownInput, bool logTicks = true)
        : clientEnd(hub.connect(linkOf(latencyUs, 11), linkOf(latencyUs, 12))), server(clock, std::move(serverEnd)),
          client(kr::net::ClientConfig{}, *clientEnd, clock, [this, own](const WorldState&, uint8_t, Tick t) {
              sampled.push_back(t);
              return own(t);
          })
    {
        client.setReconcileLog([this](const kr::net::ReconcileRecord& r) { reconciles.push_back(r); });
        if (logTicks) {
            client.setTickLog([this](const kr::net::TickLogEntry& e) { tickLog.push_back(e); });
        }
    }

    void pumpOnce()
    {
        clock.advanceUs(kMs);
        server.pump();
        client.pump();
        ++pumps;
        for (const kr::net::LedgerAction& a : client.ledger().actions()) {
            actions.push_back(a);
            actionPump.push_back(pumps);
        }
    }
    // The pump of the first action of this kind for this event, or -1.
    [[nodiscard]] int pumpOf(kr::net::LedgerActionKind kind, EventKind event, Tick tick) const
    {
        for (size_t i = 0; i < actions.size(); ++i) {
            if (actions[i].kind == kind && actions[i].event.kind == event && actions[i].event.tick == tick) {
                return actionPump[i];
            }
        }
        return -1;
    }
    void run(int64_t us, const std::function<void()>& each = {})
    {
        for (int64_t t = 0; t < us; t += kMs) {
            pumpOnce();
            if (each) {
                each();
            }
        }
    }

    // The hash of the last time the client logged each tick.
    [[nodiscard]] std::map<Tick, uint64_t> finalHashes() const
    {
        std::map<Tick, uint64_t> hashes;
        for (const kr::net::TickLogEntry& e : tickLog) {
            hashes[e.tick] = e.hashAtTick;
        }
        return hashes;
    }
    // How many of the server's ticks in [from, to] the client's final log disagrees with, bit for bit.
    [[nodiscard]] int disagreements(Tick from, Tick to) const
    {
        const std::map<Tick, uint64_t> mine = finalHashes();
        int bad = 0;
        for (Tick t = from; t <= to; ++t) {
            const auto a = mine.find(t);
            const auto b = server.hashAt.find(t);
            bad += (a == mine.end() || b == server.hashAt.end() || a->second != b->second) ? 1 : 0;
        }
        return bad;
    }
    [[nodiscard]] int triggers(kr::net::ReplayTrigger trigger) const
    {
        return static_cast<int>(std::ranges::count(reconciles, trigger, &kr::net::ReconcileRecord::trigger));
    }
    [[nodiscard]] const kr::net::ReconcileRecord* first(kr::net::ReplayTrigger trigger) const
    {
        const auto it = std::ranges::find(reconciles, trigger, &kr::net::ReconcileRecord::trigger);
        return it == reconciles.end() ? nullptr : &*it;
    }
};

[[nodiscard]] inline int count(const std::vector<kr::net::LedgerAction>& actions, kr::net::LedgerActionKind kind,
                               EventKind event, Tick tick)
{
    return static_cast<int>(std::ranges::count_if(actions, [&](const kr::net::LedgerAction& a) {
        return a.kind == kind && a.event.kind == event && a.event.tick == tick;
    }));
}

} // namespace kr::test::client
