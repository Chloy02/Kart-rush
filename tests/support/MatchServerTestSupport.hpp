// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Shared by the tests of the match server (MatchServerTest.cpp, MatchServerSnapshotTest.cpp): a fake client built from
// Wire, Task 7's messages and the SnapshotDecoder, a match in virtual time (the loopback hub, a ManualClock and the
// server on the heap, as it is large), and the few ways a test reaches into the server's world. A test includes it as
// "support/MatchServerTestSupport.hpp".
//
// Everything is in kr::test::server (as ClientTestRig.hpp's is in kr::test::client), because these types have external
// linkage: a test file that defined its own Rig, FakeClient or Snap in kr::test would silently break the one-definition
// rule.
//
// No TEST_CASE lives here: each ctest test runs one file's cases (--source-file), and a case defined in a header would
// be attributed to whichever file included it.
#pragma once

#include "core/BuildFingerprint.hpp"
#include "net/Clock.hpp"
#include "net/model/InputPipeline.hpp"
#include "net/model/SnapshotCodec.hpp"
#include "net/model/Wire.hpp"
#include "net/server/MatchServer.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "net/transport/Transport.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/tools/MixedScenario.hpp"
#include "sim/world/EntityState.hpp"
#include "sim/world/EntityStore.hpp"
#include "support/InputTestSupport.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace kr::test::server {

using namespace kr::net;
using kr::sim::EventKind;
using kr::sim::InputCmd;
using kr::sim::SimEvent;
using kr::sim::Tick;
using kr::sim::WorldState;

// One complete snapshot a fake client decoded. `full` says it came as parts, `size` is the packet that completed it.
struct Snap {
    SnapshotContent content;
    bool full = false;
    size_t size = 0;
};

// A client as the wire sees it: it says Hello, decodes what the server sends, and sends what a test tells it to.
class FakeClient {
  public:
    FakeClient(LoopbackHub& hub, size_t index, LinkConditions up, LinkConditions down)
        : end(hub.connect(withSeed(up, index * 1000 + 2), withSeed(down, index * 1000 + 3))),
          decoder(std::make_unique<SnapshotDecoder>())
    {
        snaps.reserve(160);
    }

    void hello(uint16_t version = kProtocolVersion, uint64_t fingerprint = core::kBuildFingerprint)
    {
        Hello h;
        h.protocolVersion = version;
        h.buildFingerprint = fingerprint;
        std::array<uint8_t, kMaxPacketPayload> bytes{};
        send(Channel::Reliable, std::span<const uint8_t>(bytes).first(encode(h, bytes)));
    }

    void send(Channel channel, std::span<const uint8_t> bytes) { end->send(0, channel, bytes); }

    // An InputUp with `run` that acks `ack`. The encoder sends no ack that is newer than the run's newest input.
    void sendUp(const InputRun& run, std::optional<Tick> ack = std::nullopt)
    {
        InputUpMsg m;
        m.inputs = run;
        m.ackedSnapshot = ack;
        m.timeMs = clockMs;
        std::array<uint8_t, kMaxPacketPayload> bytes{};
        const size_t size = encode(m, bytes);
        REQUIRE(size > 0);
        send(Channel::Inputs, std::span<const uint8_t>(bytes).first(size));
    }

    // Acks snapshot t, with a zero input for that very tick (which the server sees as a late one).
    void ack(Tick t) { sendUp(runOf(t, {InputCmd{}}), t); }

    // Acks the newest complete snapshot, as the real client does.
    void ackNewest()
    {
        REQUIRE(decoder->newestComplete() != kNoBaseline);
        lastAcked = decoder->newestComplete();
        ack(lastAcked);
    }

    // Once per new `next`, sends the input of tick next + ahead (cmdOf's): a client that keeps its inputs `ahead`
    // early.
    void driveAhead(Tick next, int ahead, InputCmd (*cmdOf)(Tick))
    {
        const Tick tag = next + static_cast<Tick>(ahead);
        if (tag > lastTag) {
            lastTag = tag;
            sendUp(runOf(tag, {cmdOf(tag)}));
        }
    }

    void poll()
    {
        TransportEvent event;
        while (end->poll(event)) {
            if (event.type == TransportEventType::Received) {
                onPacket(event.packet.view());
            }
        }
        if (autoAck && decoder->newestComplete() != kNoBaseline && decoder->newestComplete() != lastAcked) {
            ackNewest();
        }
    }

    // The snapshot of `tick`, which must have arrived: a test that needs one fails here rather than on a null pointer.
    [[nodiscard]] const Snap& snap(Tick tick) const
    {
        const Snap* s = snapAt(tick);
        REQUIRE(s != nullptr);
        return *s;
    }

    [[nodiscard]] const Snap* snapAt(Tick tick) const
    {
        for (const Snap& s : snaps) {
            if (s.content.header.tick == tick) {
                return &s;
            }
        }
        return nullptr;
    }

    std::unique_ptr<Transport> end;
    std::unique_ptr<SnapshotDecoder> decoder;
    std::optional<Welcome> welcome;
    std::optional<RejectReason> reject;
    std::vector<Snap> snaps;
    std::vector<InputRelayMsg> relays;
    std::set<SimEvent> events; // every event any snapshot carried
    int packets = 0;
    bool autoAck = false;
    uint16_t clockMs = 0; // the timeMs of every InputUp: the server echoes the newest
    Tick lastTag = 0, lastAcked = kNoBaseline;

  private:
    static LinkConditions withSeed(LinkConditions c, size_t seed)
    {
        c.seed = seed;
        return c;
    }

    void onPacket(std::span<const uint8_t> bytes)
    {
        ++packets;
        const std::optional<MessageType> type = peekType(bytes);
        if (type == MessageType::Welcome) {
            Welcome w;
            if (decode(bytes, w)) {
                welcome = w;
            }
        } else if (type == MessageType::Reject) {
            Reject r;
            if (decode(bytes, r)) {
                reject = r.reason;
            }
        } else if (type == MessageType::InputRelay) {
            InputRelayMsg m;
            REQUIRE(decode(bytes, m));
            relays.push_back(m);
        } else if (type == MessageType::Snapshot || type == MessageType::SnapshotPart) {
            Snap s;
            // Stale, NeedOtherPart and a second full set assembling are normal traffic on the unsequenced channel.
            if (decoder->decode(bytes, s.content) == DecodeStatus::Complete) {
                s.full = type == MessageType::SnapshotPart;
                s.size = bytes.size();
                for (int i = 0; i < s.content.eventCount; ++i) {
                    events.insert(s.content.events[static_cast<size_t>(i)]);
                }
                snaps.push_back(std::move(s));
            }
        }
    }
};

// A match in virtual time: a server on the heap (it is large), and fake clients on links that start instant. It
// records every tick the server reports and every event the sim made.
struct Rig {
    ManualClock clock;
    LoopbackHub hub{clock};
    std::unique_ptr<Transport> serverEnd = hub.listen();
    std::unique_ptr<MatchServer> server;
    std::vector<std::unique_ptr<FakeClient>> clients;
    std::vector<ServerTickRecord> records;
    std::vector<SimEvent> events;
    int64_t startUs = -1;

    explicit Rig(uint8_t expectedSeats = 1, MatchConfig cfg = {})
    {
        cfg.expectedSeats = expectedSeats;
        server = std::make_unique<MatchServer>(std::move(cfg), *serverEnd, clock);
        server->setTickObserver([this](const ServerTickRecord& r, std::span<const SimEvent> e) {
            records.push_back(r);
            events.insert(events.end(), e.begin(), e.end());
        });
    }

    FakeClient& add(LinkConditions up = {}, LinkConditions down = {})
    {
        clients.push_back(std::make_unique<FakeClient>(hub, clients.size(), up, down));
        return *clients.back();
    }

    // A client that has said Hello, and the pump that seats it.
    FakeClient& join(LinkConditions up = {}, LinkConditions down = {})
    {
        FakeClient& c = add(up, down);
        c.hello();
        pump();
        return c;
    }

    void pump(int64_t us = 1000)
    {
        clock.advanceUs(us);
        server->pump();
        if (startUs < 0 && server->started()) {
            startUs = clock.nowUs();
        }
        for (const auto& c : clients) {
            c->poll();
        }
    }

    // Pumps 1 ms at a time (so at most one tick per pump) until n ticks have run; beforePump runs ahead of each pump.
    void runToTick(Tick n, const std::function<void()>& beforePump = {})
    {
        for (Tick guard = 0; server->tick() < n; ++guard) {
            REQUIRE(guard < 100 * (n + 1));
            if (beforePump) {
                beforePump();
            }
            pump();
        }
    }
};

// A brain whose input for a tick is a function of it alone, so that a test can say what each plan tick put in.
inline InputCmd brainCmd(Tick t)
{
    return cmd(static_cast<int>(t % 100) - 50, 100, t % 3 == 0 ? sim::kFireHeld : uint8_t{0});
}

// The state a test may write between pumps, at a tick that has not run yet: the server owns it, and the test plays
// a world that the sim could not reach on its own.
inline WorldState& liveState(MatchServer& s)
{
    return const_cast<WorldState&>(s.state());
}

// `count` TestMines owned by seats 1..4, on kart 0: each reports a hit and despawns in the next tick (two events).
inline void injectMines(MatchServer& s, int count)
{
    WorldState& w = liveState(s);
    sim::EventBuffer scratch;
    for (int i = 0; i < count; ++i) {
        sim::SpawnRequest r;
        r.kind = sim::EntityKind::TestMine;
        r.ownerSeat = static_cast<uint8_t>(1 + i / sim::kMaxTrapsPerOwner);
        r.position = w.karts[0].position;
        static_cast<void>(sim::spawnEntity(w, r, scratch));
    }
}

// S1's 64-bouncer load with all eight karts, trimmed to `keep` bouncers.
inline void installStressWorld(MatchServer& s, size_t keep)
{
    WorldState& w = liveState(s);
    sim::setupMixedScenario(w, sim::HandlingDef{}, sim::MixedScenarioOptions{sim::Site::Open, 64, true});
    sim::EventBuffer scratch;
    while (w.entityCount > keep && w.entityCount <= sim::kMaxEntities) {
        sim::despawnEntity(w, sim::EntityId{w.entities[w.entityCount - 1].id}, scratch);
    }
}

// What the delta of `s` against `baseline` would take with no events: whether the server could have sent it.
inline DeltaEncodeResult zeroEventDelta(const Snap& s, const Snap& baseline)
{
    SnapshotContent c = s.content;
    c.eventCount = 0;
    std::array<uint8_t, kMaxPacketPayload> out{};
    return encodeDeltaSnapshot(c, baseline.content.state, out);
}

inline const sim::HandlingDef kDefaultHandling{};

} // namespace kr::test::server
