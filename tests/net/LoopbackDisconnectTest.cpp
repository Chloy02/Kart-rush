// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Disconnecting over the loopback transport (Task 6): when each end hears of it, what it takes with it, and that it
// leaves every other client's link alone. The link conditions and the delivery rules are in LoopbackTransportTest.cpp.
#include "net/Clock.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "net/transport/Transport.hpp"
#include "support/LoopbackTestSupport.hpp"

#include <cstdint>
#include <doctest/doctest.h>
#include <memory>
#include <vector>

using namespace kr::net;
using kr::test::anythingDue;
using kr::test::conditions;
using kr::test::drain;
using kr::test::nextEvent;
using kr::test::numbered;
using kr::test::Pair;

namespace {

constexpr uint32_t kOneWayUs = 75'000; // ADR-005's 150 ms profile: 75 ms each way ...
constexpr uint32_t kJitterUs = 10'000; // ... ± 10 ms

} // namespace

TEST_SUITE("net/transport") {
TEST_CASE("a disconnect arrives one latency later, after earlier Reliable packets, and drops what was coming back")
{
    Pair pair(conditions(30'000), conditions(50'000));
    pair.settle(50'000);
    REQUIRE(pair.client->send(0, Channel::Reliable, numbered(1))); // due at 80,000
    REQUIRE(pair.server->send(1, Channel::Reliable, numbered(2))); // due at 100,000, but its receiver leaves first
    REQUIRE(pair.server->send(1, Channel::Snapshots, numbered(3)));
    pair.clock.advanceUs(1000);
    pair.client->disconnect(0); // due at 81,000

    pair.clock.advanceUs(28'999); // 79,999
    CHECK_FALSE(anythingDue(*pair.server));
    pair.clock.advanceUs(1);
    CHECK(nextEvent(*pair.server).type == TransportEventType::Received);
    pair.clock.advanceUs(999); // 80,999
    CHECK_FALSE(anythingDue(*pair.server));
    pair.clock.advanceUs(1);
    const TransportEvent gone = nextEvent(*pair.server);
    CHECK(gone.type == TransportEventType::Disconnected);
    CHECK(gone.packet.peer == 1);
    CHECK_FALSE(anythingDue(*pair.server));

    // The end that closed it hears nothing more, and can send nothing.
    CHECK_FALSE(pair.client->send(0, Channel::Reliable, numbered(4)));
    CHECK_FALSE(pair.server->send(1, Channel::Reliable, numbered(5)));
    pair.clock.advanceUs(1'000'000);
    CHECK_FALSE(anythingDue(*pair.client));
    const LinkStats down = pair.hub.stats(1).down; // what was still on its way to the departed end is lost
    CHECK(down.packetsSent == 2);
    CHECK(down.delivered == 0);
    CHECK(down.lost == 2);
}

TEST_CASE("a disconnect by the server, or by a destroyed endpoint, reaches the other end after its latency")
{
    Pair pair(conditions(30'000), conditions(50'000));
    pair.settle(50'000);
    pair.server->disconnect(1);
    CHECK_FALSE(pair.server->send(1, Channel::Reliable, numbered(1)));
    pair.clock.advanceUs(49'999);
    CHECK_FALSE(anythingDue(*pair.client));
    pair.clock.advanceUs(1);
    const TransportEvent fromServer = nextEvent(*pair.client);
    CHECK(fromServer.type == TransportEventType::Disconnected);
    CHECK(fromServer.packet.peer == 0);

    Pair second(conditions(30'000), conditions(50'000));
    second.settle(50'000);
    second.client.reset(); // destroying an endpoint disconnects it
    CHECK_FALSE(second.server->send(1, Channel::Reliable, numbered(1)));
    second.clock.advanceUs(29'999);
    CHECK_FALSE(anythingDue(*second.server));
    second.clock.advanceUs(1);
    const TransportEvent fromClient = nextEvent(*second.server);
    CHECK(fromClient.type == TransportEventType::Disconnected);
    CHECK(fromClient.packet.peer == 1);
}

TEST_CASE("a packet that would land after the Disconnected is discarded, not delivered late")
{
    // The client sends one packet and disconnects at once. Its Disconnected is due at exactly 75,000 µs; the packet,
    // with ± 10 ms of jitter, lands before or after that, and may never come after it.
    int before = 0;
    int after = 0;
    for (uint64_t seed = 1; seed <= 64; ++seed) {
        Pair pair(conditions(kOneWayUs, kJitterUs, 0, seed), conditions(0));
        REQUIRE(pair.client->send(0, Channel::Snapshots, numbered(1)));
        pair.client->disconnect(0);
        pair.clock.advanceUs(1'000'000);

        bool receivedPacket = false;
        bool disconnected = false;
        TransportEvent event;
        while (pair.server->poll(event)) {
            if (event.type == TransportEventType::Received) {
                CHECK_FALSE(disconnected); // nothing arrives after the link is gone
                receivedPacket = true;
            } else if (event.type == TransportEventType::Disconnected) {
                disconnected = true;
            }
        }
        CHECK(disconnected);
        const LinkStats up = pair.hub.stats(1).up;
        CHECK(up.packetsSent == 1);
        CHECK(up.delivered == (receivedPacket ? 1u : 0u));
        CHECK(up.lost == (receivedPacket ? 0u : 1u));
        ++(receivedPacket ? before : after);
    }
    CHECK(before > 0);
    CHECK(after > 0);
}

TEST_CASE("a disconnect leaves the other clients' packets alone, whichever end closes it")
{
    // Client 1 is 10 ms from the server and client 2 is 30 ms away. Client 2's packet to the server and the server's
    // to client 2 are both still on the wire, due after client 1's link is gone, when client 1 leaves or is dropped.
    for (const bool byServer : {true, false}) {
        INFO("the server closes client 1's link: " << byServer);
        ManualClock clock;
        LoopbackHub hub(clock);
        const std::unique_ptr<Transport> server = hub.listen();
        const std::unique_ptr<Transport> first = hub.connect(conditions(10'000), conditions(10'000));
        const std::unique_ptr<Transport> second = hub.connect(conditions(30'000), conditions(30'000));
        clock.advanceUs(30'000);
        CHECK(drain(*server).empty()); // the three Connected events are taken, which drain skips
        CHECK(drain(*first).empty());
        CHECK(drain(*second).empty());

        REQUIRE(second->send(0, Channel::Reliable, numbered(2))); // due at 60,000
        REQUIRE(server->send(2, Channel::Reliable, numbered(3))); // due at 60,000
        if (byServer) {
            server->disconnect(1);
        } else {
            first->disconnect(0);
        }
        clock.advanceUs(30'000);

        CHECK(drain(*server) == std::vector<uint32_t>{2});
        CHECK(drain(*second) == std::vector<uint32_t>{3});
        // Neither link of client 2 lost or delayed anything, and client 1's carried nothing to lose.
        for (const PeerId peer : {PeerId{1}, PeerId{2}}) {
            const LinkPairStats stats = hub.stats(peer);
            CHECK(stats.up.lost == 0);
            CHECK(stats.down.lost == 0);
        }
        CHECK(hub.stats(2).up.delivered == 1);
        CHECK(hub.stats(2).down.delivered == 1);
    }
}
} // TEST_SUITE("net/transport")
