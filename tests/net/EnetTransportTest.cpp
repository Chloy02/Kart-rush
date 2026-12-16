// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M5 Task 2: ENet behind Transport (D2, D10), and ENet's link proof now that LinkProofTest is gone. Every case runs on
// 127.0.0.1 with ephemeral ports (rule P11) and lowered timeouts, so the file ends in seconds of wall-clock time. It is
// not real-time-only: the Linux container and Wine run it too, which is the Winsock path the exit check's Wine client
// needs.
#include "net/transport/EnetTransport.hpp"

#include "net/transport/Transport.hpp"
#include "net/transport/UdpSocket.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <initializer_list>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

using namespace kr::net;

namespace {

using std::chrono::milliseconds;
using SteadyTime = std::chrono::steady_clock;

constexpr TransportEventType kConnected = TransportEventType::Connected;
constexpr TransportEventType kDisconnected = TransportEventType::Disconnected;
constexpr TransportEventType kReceived = TransportEventType::Received;

// Short timeouts, so that a vanished peer is noticed in about a second.
EnetLimits fastLimits()
{
    EnetLimits limits;
    limits.timeoutMinMs = 500;
    limits.timeoutMaxMs = 1'000;
    return limits;
}

// 192.0.2.1 (TEST-NET-1, RFC 5737): an address outside the machine that no test may reach.
NetAddress outside(uint16_t port)
{
    const std::array<uint8_t, 4> bytes = {192, 0, 2, 1};
    NetAddress a;
    std::memcpy(&a.hostBe, bytes.data(), bytes.size());
    a.port = port;
    return a;
}

std::vector<uint8_t> bytesOf(const Packet& packet)
{
    const std::span<const uint8_t> view = packet.view();
    return {view.begin(), view.end()};
}

// One end, and every event it has polled so far.
struct End {
    std::unique_ptr<EnetTransport> transport;
    std::vector<TransportEvent> events;

    // One pump, as the server and the client do it: drain poll(), then flush().
    void pump()
    {
        TransportEvent e;
        while (transport->poll(e)) {
            events.push_back(e);
        }
        transport->flush();
    }
    [[nodiscard]] int count(TransportEventType type, PeerId peer) const
    {
        return static_cast<int>(std::count_if(events.begin(), events.end(), [&](const TransportEvent& e) {
            return e.type == type && e.packet.peer == peer;
        }));
    }
    [[nodiscard]] std::vector<PeerId> connectedPeers() const
    {
        std::vector<PeerId> peers;
        for (const TransportEvent& e : events) {
            if (e.type == kConnected) {
                peers.push_back(e.packet.peer);
            }
        }
        return peers;
    }
    [[nodiscard]] std::vector<Packet> received() const
    {
        std::vector<Packet> packets;
        for (const TransportEvent& e : events) {
            if (e.type == kReceived) {
                packets.push_back(e.packet);
            }
        }
        return packets;
    }
};

// Pumps the ends about every millisecond until done() holds (true) or `limit` passes (false).
template <class Done>
bool pumpUntil(std::initializer_list<End*> ends, Done done, milliseconds limit = milliseconds(3'000))
{
    const SteadyTime::time_point deadline = SteadyTime::now() + limit;
    while (SteadyTime::now() < deadline) {
        for (End* end : ends) {
            end->pump();
        }
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(milliseconds(1));
    }
    return false;
}

End listening(const EnetLimits& limits = fastLimits())
{
    REQUIRE(loopbackOnly()); // P11: the binary's guard is on before any socket here opens
    End server{EnetTransport::listen(loopbackAddress(0), limits), {}};
    REQUIRE(server.transport != nullptr);
    REQUIRE(server.transport->localPort() != 0);
    return server;
}

End connecting(const End& server)
{
    End client{EnetTransport::connect(loopbackAddress(server.transport->localPort()), fastLimits()), {}};
    REQUIRE(client.transport != nullptr);
    return client;
}

// A client of `server`, pumped with it until both ends see the link, which the server names `expectedId`.
End connected(End& server, PeerId expectedId)
{
    End client = connecting(server);
    REQUIRE(pumpUntil({&server, &client},
                      [&] { return client.count(kConnected, 0) == 1 && server.count(kConnected, expectedId) == 1; }));
    return client;
}

} // namespace

TEST_SUITE("net/enet-transport") {
TEST_CASE("both ends get Connected; the server names clients 1, 2, ... in connect order and never reuses an id")
{
    End server = listening();
    End first = connected(server, 1);
    End second = connected(server, 2);

    first.transport->disconnect(0);
    REQUIRE(pumpUntil({&server, &first, &second}, [&] { return server.count(kDisconnected, 1) == 1; }));
    End third = connected(server, 3);

    CHECK(server.connectedPeers() == std::vector<PeerId>{1, 2, 3});
    CHECK(first.count(kDisconnected, 0) == 0); // the closer hears nothing more
    CHECK(second.count(kDisconnected, 0) == 0);
}

TEST_CASE("a packet on each of the three channels arrives with its channel and bytes")
{
    End server = listening();
    End client = connected(server, 1);
    const std::vector<uint8_t> reliable = {1, 2, 3}, inputs = {4, 5}, snapshots = {6};
    REQUIRE(client.transport->send(0, Channel::Reliable, reliable));
    REQUIRE(client.transport->send(0, Channel::Inputs, inputs));
    REQUIRE(client.transport->send(0, Channel::Snapshots, snapshots));
    REQUIRE(server.transport->send(1, Channel::Snapshots, snapshots));
    REQUIRE(
        pumpUntil({&server, &client}, [&] { return server.received().size() == 3 && client.received().size() == 1; }));

    for (const Packet& p : server.received()) {
        CHECK(p.peer == 1);
        const std::vector<uint8_t>& sent = p.channel == Channel::Reliable ? reliable
                                           : p.channel == Channel::Inputs ? inputs
                                                                          : snapshots;
        CHECK(bytesOf(p) == sent);
    }
    std::vector<Channel> channels;
    for (const Packet& p : server.received()) {
        channels.push_back(p.channel);
    }
    std::sort(channels.begin(), channels.end());
    CHECK(channels == std::vector<Channel>{Channel::Reliable, Channel::Inputs, Channel::Snapshots});

    const Packet down = client.received().front();
    CHECK(down.peer == 0);
    CHECK(down.channel == Channel::Snapshots);
    CHECK(bytesOf(down) == snapshots);
}

TEST_CASE("send refuses 1,361 B, a channel above 2 and an unknown peer; 1,360 B unreliable is one datagram")
{
    End server = listening();
    End client = connected(server, 1);
    const std::vector<uint8_t> tooBig(kMaxPacketPayload + 1, 7), largest(kMaxPacketPayload, 9), small = {1};
    CHECK_FALSE(client.transport->send(0, Channel::Inputs, tooBig));
    CHECK_FALSE(client.transport->send(0, static_cast<Channel>(3), small));
    CHECK_FALSE(client.transport->send(1, Channel::Reliable, small)); // a client's one peer is the server, 0
    CHECK_FALSE(server.transport->send(2, Channel::Reliable, small));

    static_cast<void>(pumpUntil({&server, &client}, [] { return false; }, milliseconds(50))); // the handshake's acks
    const uint64_t before = client.transport->stats().datagramsSent;
    REQUIRE(client.transport->send(0, Channel::Inputs, largest));
    client.transport->flush();
    CHECK(client.transport->stats().datagramsSent == before + 1);

    REQUIRE(pumpUntil({&server, &client}, [&] { return server.received().size() == 1; }));
    CHECK(bytesOf(server.received().front()) == largest);
}

TEST_CASE("disconnect gives the other end Disconnected, and the closer hears nothing more")
{
    End server = listening();
    End client = connected(server, 1);
    const std::vector<uint8_t> small = {1};

    server.transport->disconnect(1);
    CHECK_FALSE(server.transport->send(1, Channel::Reliable, small));
    REQUIRE(pumpUntil({&server, &client}, [&] { return client.count(kDisconnected, 0) == 1; }));
    CHECK_FALSE(client.transport->send(0, Channel::Reliable, small));

    static_cast<void>(pumpUntil({&server, &client}, [] { return false; }, milliseconds(200)));
    CHECK(server.count(kDisconnected, 1) == 0);
}

TEST_CASE("a reliable packet sent just before disconnect, a Reject, still arrives, and then Disconnected")
{
    End server = listening();
    End client = connected(server, 1);
    const std::vector<uint8_t> reject = {9, 8, 7};

    REQUIRE(server.transport->send(1, Channel::Reliable, reject));
    server.transport->disconnect(1); // at once: no pump or flush between
    REQUIRE(pumpUntil({&server, &client}, [&] { return client.count(kDisconnected, 0) == 1; }));
    REQUIRE(client.received().size() == 1);
    CHECK(bytesOf(client.received().front()) == reject);
    CHECK(client.events.back().type == kDisconnected); // the packet came first

    static_cast<void>(pumpUntil({&server, &client}, [] { return false; }, milliseconds(200)));
    CHECK(server.count(kDisconnected, 1) == 0); // the closer still hears nothing more
}

TEST_CASE("a client destroyed without disconnecting gives the server Disconnected within timeoutMaxMs + 1 s")
{
    End server = listening();
    {
        const End client = connected(server, 1);
    }
    CHECK(pumpUntil(
        {&server}, [&] { return server.count(kDisconnected, 1) == 1; },
        milliseconds(fastLimits().timeoutMaxMs + 1'000)));
}

TEST_CASE("a client that falls silent times out at the server within timeoutMaxMs + 1 s")
{
    End server = listening();
    const End client = connected(server, 1);
    // The client is never pumped again: it acknowledges nothing, as if its machine had gone.
    CHECK(pumpUntil(
        {&server}, [&] { return server.count(kDisconnected, 1) == 1; },
        milliseconds(fastLimits().timeoutMaxMs + 1'000)));
}

TEST_CASE("a burst of 300 unreliable packets is cut to the token bucket, and the excess is dropped and counted")
{
    const EnetLimits limits = fastLimits(); // 120 packets/s, burst 60
    End server = listening(limits);
    const SteadyTime::time_point start = SteadyTime::now(); // no later than the bucket's start, at Connected
    End client = connected(server, 1);
    const std::vector<uint8_t> payload = {1, 2, 3, 4};
    for (int i = 0; i < 300; ++i) {
        REQUIRE(client.transport->send(0, Channel::Snapshots, payload));
    }
    client.transport->flush();
    // On 127.0.0.1 none is lost, and unsequenced none is dropped as stale: each is either delivered or counted.
    REQUIRE(pumpUntil({&server, &client},
                      [&] { return server.received().size() + server.transport->stats().rateLimited == 300; }));

    const double elapsed = std::chrono::duration<double>(SteadyTime::now() - start).count();
    CHECK(server.transport->stats().rateLimited > 0);
    CHECK(static_cast<double>(server.received().size()) <= limits.burst + limits.packetsPerSecond * elapsed + 1.0);
    CHECK(client.transport->stats().rateLimited == 0); // the connecting side applies no bucket
    CHECK(server.count(kDisconnected, 1) == 0);        // unreliable excess never kicks
}

TEST_CASE("M2: reliable packets over the bucket are delivered, never dropped (ENet has acknowledged them), and more "
          "than reliableExcessKick of them disconnect the peer")
{
    EnetLimits limits = fastLimits();
    limits.burst = 10;
    limits.packetsPerSecond = 0; // no refill, so the counts are exact
    limits.reliableExcessKick = 20;
    End server = listening(limits);
    End client = connected(server, 1);
    const std::vector<uint8_t> payload = {1, 2, 3, 4};
    for (int i = 0; i < 30; ++i) { // 10 in the bucket, 20 over it: not yet more than 20
        REQUIRE(client.transport->send(0, Channel::Reliable, payload));
    }
    client.transport->flush();
    REQUIRE(pumpUntil({&server, &client}, [&] { return server.received().size() == 30; }));
    CHECK(server.transport->stats().rateLimited == 0);
    CHECK(server.count(kDisconnected, 1) == 0);

    for (int i = 0; i < 5; ++i) { // the first is one too many: the server lets the peer go
        REQUIRE(client.transport->send(0, Channel::Reliable, payload));
    }
    client.transport->flush();
    REQUIRE(pumpUntil({&server, &client}, [&] { return client.count(kDisconnected, 0) == 1; }));
    CHECK(server.count(kDisconnected, 1) == 1);
    CHECK(server.received().size() == 30);
    CHECK(server.transport->stats().kicked == 1);
    CHECK_FALSE(server.transport->send(1, Channel::Reliable, payload));
}

TEST_CASE("with one peer slot, a second client never gets Connected, and hears Disconnected")
{
    EnetLimits limits = fastLimits();
    limits.peers = 1;
    End server = listening(limits);
    End first = connected(server, 1);
    End second = connecting(server);

    CHECK(pumpUntil(
        {&server, &first, &second}, [&] { return second.count(kDisconnected, 0) == 1; },
        milliseconds(limits.timeoutMaxMs + 2'000)));
    CHECK(second.count(kConnected, 0) == 0);
    CHECK(server.connectedPeers() == std::vector<PeerId>{1});
    CHECK(first.count(kDisconnected, 0) == 0);
}

TEST_CASE("P11: neither factory reaches outside 127.0.0.0/8 with the guard on")
{
    REQUIRE(loopbackOnly());
    CHECK(EnetTransport::listen(anyAddress(0)) == nullptr);
    CHECK(EnetTransport::listen(outside(0)) == nullptr);
    CHECK(EnetTransport::connect(outside(47831)) == nullptr);
}

TEST_CASE("peerAddress gives each end the other's 127.0.0.1 address, and nothing for an unknown peer")
{
    End server = listening();
    End client = connected(server, 1);

    const std::optional<NetAddress> clientSeen = server.transport->peerAddress(1);
    REQUIRE(clientSeen.has_value());
    CHECK(clientSeen->hostBe == loopbackAddress(0).hostBe);
    CHECK(clientSeen->port == client.transport->localPort());
    CHECK(client.transport->peerAddress(0) == loopbackAddress(server.transport->localPort()));
    CHECK_FALSE(server.transport->peerAddress(2).has_value());
    CHECK_FALSE(client.transport->peerAddress(1).has_value());
}
} // TEST_SUITE("net/enet-transport")
