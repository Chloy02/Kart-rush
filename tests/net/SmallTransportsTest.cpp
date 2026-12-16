// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M5 Task 1's small transports: UdpSocket on 127.0.0.1 (P11: every socket here is loopback, on an ephemeral port), the
// owner-fed SubTransport, the MergedTransport of the listen host (D3), and Transport::flush() at the end of every pump
// of the server and the client (D2).
#include "net/Clock.hpp"
#include "net/client/PredictedClient.hpp"
#include "net/server/MatchServer.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "net/transport/MergedTransport.hpp"
#include "net/transport/SubTransport.hpp"
#include "net/transport/Transport.hpp"
#include "net/transport/UdpSocket.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <memory>
#include <optional>
#include <span>
#include <thread>
#include <utility>
#include <vector>

using namespace kr::net;

namespace {

// A transport that counts what reaches it and forwards everything else, so a test sees a flush.
class CountingTransport final : public Transport {
  public:
    explicit CountingTransport(Transport& under) : under_(under) {}
    bool send(PeerId peer, Channel channel, std::span<const uint8_t> payload) override
    {
        ++sends;
        return under_.send(peer, channel, payload);
    }
    bool poll(TransportEvent& out) override { return under_.poll(out); }
    void disconnect(PeerId peer) override { under_.disconnect(peer); }
    void flush() override
    {
        ++flushes;
        sendsAtFlush = sends;
    }
    int sends = 0, flushes = 0, sendsAtFlush = 0;

  private:
    Transport& under_;
};

TransportEvent received(PeerId peer, std::vector<uint8_t> bytes)
{
    TransportEvent e;
    e.type = TransportEventType::Received;
    e.packet.peer = peer;
    e.packet.size = static_cast<uint16_t>(bytes.size());
    std::copy(bytes.begin(), bytes.end(), e.packet.bytes.begin());
    return e;
}

TransportEvent connected(PeerId peer)
{
    TransportEvent e;
    e.type = TransportEventType::Connected;
    e.packet.peer = peer;
    return e;
}

std::vector<uint8_t> bytesOf(const TransportEvent& e)
{
    const std::span<const uint8_t> v = e.packet.view();
    return {v.begin(), v.end()};
}

// The next datagram on `socket`, waiting up to a second for it: loopback delivery is near-instant, but not promised.
std::optional<std::size_t> receiveSoon(UdpSocket& socket, std::span<uint8_t> into, NetAddress& from)
{
    for (int i = 0; i < 1000; ++i) {
        if (const std::optional<std::size_t> size = socket.receive(into, from)) {
            return size;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return std::nullopt;
}

kr::sim::InputCmd noInput(const kr::sim::WorldState&, uint8_t, kr::sim::Tick)
{
    return {};
}

} // namespace

TEST_SUITE("net/small-transports") {
TEST_CASE("two UDP sockets on 127.0.0.1:0 exchange datagrams, and local() gives the real port")
{
    // open() sets ENet up itself (ensureEnet, I5): no test calls enet_initialize, so under Wine this case runs alone.
    const std::unique_ptr<UdpSocket> a = UdpSocket::open(loopbackAddress(0));
    const std::unique_ptr<UdpSocket> b = UdpSocket::open(loopbackAddress(0));
    REQUIRE(a != nullptr);
    REQUIRE(b != nullptr);
    CHECK(a->local().loopback());
    CHECK(a->local().port != 0);
    CHECK(a->local() != b->local());

    std::array<uint8_t, 64> buffer{};
    NetAddress from;
    CHECK_FALSE(b->receive(buffer, from).has_value()); // non-blocking: nothing waiting

    const std::array<uint8_t, 5> hello = {1, 2, 3, 4, 5};
    REQUIRE(a->sendTo(b->local(), hello));
    const std::optional<std::size_t> size = receiveSoon(*b, buffer, from);
    REQUIRE(size.has_value());
    CHECK(*size == hello.size());
    CHECK(std::equal(hello.begin(), hello.end(), buffer.begin()));
    CHECK(from == a->local());

    // A datagram longer than the buffer is cut to it.
    std::array<uint8_t, 100> big{};
    big.fill(0x5A);
    REQUIRE(b->sendTo(a->local(), big));
    std::array<uint8_t, 10> small{};
    const std::optional<std::size_t> clipped = receiveSoon(*a, small, from);
    REQUIRE(clipped.has_value());
    CHECK(*clipped == small.size());
    CHECK(small[9] == 0x5A);
    CHECK(from == b->local());
    CHECK_FALSE(a->receive(small, from).has_value()); // the rest of it is gone
}

TEST_CASE("addresses: the dotted text, loopback, and resolving a dotted address or localhost")
{
    CHECK(loopbackAddress(47831).toString() == "127.0.0.1:47831");
    CHECK(anyAddress(0).toString() == "0.0.0.0:0");
    CHECK(broadcastAddress(47830).toString() == "255.255.255.255:47830");
    CHECK(loopbackAddress(1).loopback());
    CHECK_FALSE(anyAddress(1).loopback());
    CHECK_FALSE(broadcastAddress(1).loopback());

    const std::optional<NetAddress> dotted = resolveAddress("127.4.5.6", 9);
    REQUIRE(dotted.has_value());
    CHECK(dotted->toString() == "127.4.5.6:9");
    CHECK(dotted->loopback());
    CHECK(resolveAddress("localhost", 47831) == loopbackAddress(47831));
    CHECK(resolveAddress("127.0.0.1", 5) == loopbackAddress(5));
    CHECK_FALSE(resolveAddress("127.0.0.256", 5).has_value());
    CHECK_FALSE(resolveAddress("", 5).has_value());
}

TEST_CASE("a SubTransport hands out what its owner pushed, in order, and sends beneath")
{
    ManualClock clock;
    LoopbackHub hub(clock);
    const std::unique_ptr<Transport> server = hub.listen();
    const std::unique_ptr<Transport> client = hub.connect();
    CountingTransport counted(*client);
    SubTransport sub(counted);

    TransportEvent out;
    CHECK_FALSE(sub.poll(out));
    sub.push(connected(0));
    sub.push(received(0, {9, 8, 7}));
    sub.push(received(0, {6}));
    REQUIRE(sub.poll(out));
    CHECK(out.type == TransportEventType::Connected);
    REQUIRE(sub.poll(out));
    CHECK(bytesOf(out) == std::vector<uint8_t>{9, 8, 7});
    REQUIRE(sub.poll(out));
    CHECK(bytesOf(out) == std::vector<uint8_t>{6});
    CHECK_FALSE(sub.poll(out));

    sub.push(connected(0));
    sub.push(received(0, {1}));
    sub.clear();
    CHECK_FALSE(sub.poll(out));

    // Nothing it is given comes from beneath: the client's own Connected stays in the hub.
    const std::array<uint8_t, 2> payload = {4, 2};
    CHECK(sub.send(0, Channel::Inputs, payload));
    sub.flush();
    CHECK(counted.sends == 1);
    CHECK(counted.flushes == 1);
    REQUIRE(server->poll(out));
    CHECK(out.type == TransportEventType::Connected);
    REQUIRE(server->poll(out));
    CHECK(out.type == TransportEventType::Received);
    CHECK(out.packet.channel == Channel::Inputs);
    CHECK(bytesOf(out) == std::vector<uint8_t>{4, 2});
    sub.disconnect(0);
    REQUIRE(server->poll(out));
    CHECK(out.type == TransportEventType::Disconnected);
    CHECK_FALSE(sub.poll(out));
}

TEST_CASE("a MergedTransport serves two endpoints as one: b's peers carry bit 31 both ways")
{
    ManualClock clock;
    LoopbackHub hubA(clock), hubB(clock);
    const std::unique_ptr<Transport> serverA = hubA.listen();
    const std::unique_ptr<Transport> serverB = hubB.listen();
    CountingTransport countedA(*serverA), countedB(*serverB);
    MergedTransport merged(countedA, countedB);
    const std::unique_ptr<Transport> remote = hubA.connect();
    const std::unique_ptr<Transport> host = hubB.connect();
    CHECK(kMergedPeerBit == 0x8000'0000u);

    // a drains first, then b.
    TransportEvent out;
    REQUIRE(merged.poll(out));
    CHECK(out.type == TransportEventType::Connected);
    CHECK(out.packet.peer == 1);
    REQUIRE(merged.poll(out));
    CHECK(out.type == TransportEventType::Connected);
    CHECK(out.packet.peer == (1 | kMergedPeerBit));
    CHECK_FALSE(merged.poll(out));

    const std::array<uint8_t, 1> fromHost = {0xB0};
    const std::array<uint8_t, 1> fromRemote = {0xA0};
    REQUIRE(host->send(0, Channel::Reliable, fromHost));
    REQUIRE(remote->send(0, Channel::Reliable, fromRemote));
    REQUIRE(merged.poll(out));
    CHECK(out.packet.peer == 1);
    CHECK(bytesOf(out) == std::vector<uint8_t>{0xA0});
    REQUIRE(merged.poll(out));
    CHECK(out.packet.peer == (1 | kMergedPeerBit));
    CHECK(bytesOf(out) == std::vector<uint8_t>{0xB0});

    const std::array<uint8_t, 1> toHost = {0xB1};
    const std::array<uint8_t, 1> toRemote = {0xA1};
    CHECK(merged.send(1 | kMergedPeerBit, Channel::Snapshots, toHost));
    CHECK(merged.send(1, Channel::Snapshots, toRemote));
    CHECK_FALSE(merged.send(2 | kMergedPeerBit, Channel::Snapshots, toHost)); // b has no peer 2
    merged.flush();
    CHECK(countedA.flushes == 1);
    CHECK(countedB.flushes == 1);
    for (const auto& [end, expected] : {std::pair{host.get(), uint8_t{0xB1}}, std::pair{remote.get(), uint8_t{0xA1}}}) {
        REQUIRE(end->poll(out)); // Connected
        REQUIRE(end->poll(out));
        CHECK(out.type == TransportEventType::Received);
        CHECK(bytesOf(out) == std::vector<uint8_t>{expected});
    }

    merged.disconnect(1 | kMergedPeerBit);
    REQUIRE(host->poll(out));
    CHECK(out.type == TransportEventType::Disconnected);
    CHECK_FALSE(remote->poll(out));
}

TEST_CASE("every pump of the server and the client ends with a flush; the client says when its link is gone")
{
    ManualClock clock;
    LoopbackHub hub(clock);
    const std::unique_ptr<Transport> serverEnd = hub.listen();
    std::unique_ptr<Transport> clientEnd = hub.connect();
    CountingTransport server(*serverEnd), client(*clientEnd);
    MatchServer match(MatchConfig{}, server, clock);
    PredictedClient predicted(ClientConfig{}, client, clock, noInput);
    CHECK(predicted.connected()); // nothing has said Disconnected yet

    for (int pump = 1; pump <= 30; ++pump) {
        clock.advanceUs(5'000);
        match.pump();
        CHECK(server.flushes == pump);
        CHECK(server.sendsAtFlush == server.sends); // nothing was sent after the flush
        predicted.pump();
        CHECK(client.flushes == pump);
        CHECK(client.sendsAtFlush == client.sends);
    }
    CHECK(server.sends > 3); // Welcome and snapshots
    CHECK(client.sends > 3); // Hello and inputs
    CHECK(predicted.synced());
    CHECK(&predicted.presented() == &predicted.predicted()); // until Task 6's wreck hold
    CHECK(predicted.connected());
    CHECK_FALSE(predicted.rejected());

    server.disconnect(1);
    clock.advanceUs(5'000);
    predicted.pump();
    CHECK_FALSE(predicted.connected());
}
} // TEST_SUITE("net/small-transports")
