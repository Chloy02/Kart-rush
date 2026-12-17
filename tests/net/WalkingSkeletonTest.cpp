// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The network walking skeleton (Task 1b). The end-to-end case drives a client and a server over the loopback transport
// through public API only, so it stays valid once Tasks 20 and 21 replace the placeholder server and client. The other
// cases pin what wave A codes against: the handshake's bytes, the clocks and the transport's contract. None of them
// asserts on placeholder behaviour.
#include "core/BuildFingerprint.hpp"
#include "core/Vec3.hpp"
#include "net/Clock.hpp"
#include "net/client/PredictedClient.hpp"
#include "net/model/Wire.hpp"
#include "net/server/MatchServer.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "net/transport/Transport.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <initializer_list>
#include <memory>
#include <span>
#include <vector>

using namespace kr::net;
using kr::core::Vec3;
using kr::sim::InputCmd;
using kr::sim::Tick;
using kr::sim::WorldState;

namespace {

// The bytes of one encoded message: encode's output, cut to the size it reports.
template <typename Message> std::vector<uint8_t> encoded(const Message& m)
{
    std::array<uint8_t, kMaxPacketPayload> buffer{};
    const std::size_t size = encode(m, buffer);
    return {buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(size)};
}

// The next event on `transport`, which must have one due.
TransportEvent nextEvent(Transport& transport)
{
    TransportEvent event;
    REQUIRE(transport.poll(event));
    return event;
}

InputCmd fullThrottle(const WorldState& /*predicted*/, uint8_t /*seat*/, Tick /*tick*/)
{
    InputCmd cmd;
    cmd.throttle = 127;
    return cmd;
}

InputCmd noInput(const WorldState& /*predicted*/, uint8_t /*seat*/, Tick /*tick*/)
{
    return {};
}

} // namespace

TEST_SUITE("net/skeleton") {
TEST_CASE("one client joins and sees its kart move")
{
    ManualClock clock;
    LoopbackHub hub(clock);
    const std::unique_ptr<Transport> serverEnd = hub.listen();
    const std::unique_ptr<Transport> clientEnd = hub.connect();
    REQUIRE(serverEnd.get() != nullptr);
    REQUIRE(clientEnd.get() != nullptr);
    MatchServer server(MatchConfig{}, *serverEnd, clock);
    PredictedClient client(ClientConfig{}, *clientEnd, clock, fullThrottle);

    for (int i = 0; i < 2000; ++i) {
        clock.advanceUs(1000);
        server.pump();
        client.pump();
    }

    CHECK(client.joined());
    CHECK(client.seat() == 0);
    CHECK(server.tick() >= 119);
    // The client has the kart from the server. Without this, a client that never received any state would pass the
    // distance check below: its empty slot is all-zero bytes, at the origin, which is 129 m from seat 0's spawn.
    CHECK(client.predicted().karts[0].active == 1);
    const Vec3 spawn = kr::sim::provingGrounds().spawns[0].ground;
    const Vec3 position = client.predicted().karts[0].position;
    const float dx = position.x - spawn.x;
    const float dz = position.z - spawn.z;
    CHECK(dx * dx + dz * dz > 1.0f); // more than 1 m from the spawn, horizontally
    // ... and forward: full throttle drives along the spawn's heading, which a kart driving backwards would fail.
    const float yaw = kr::sim::provingGrounds().spawns[0].yawRad;
    CHECK(dx * std::sin(yaw) + dz * std::cos(yaw) > 1.0f);
}

TEST_CASE("a client says Hello once, when it connects, with the protocol version and this build's fingerprint")
{
    ManualClock clock;
    LoopbackHub hub(clock);
    const std::unique_ptr<Transport> serverEnd = hub.listen();
    const std::unique_ptr<Transport> clientEnd = hub.connect();
    PredictedClient client(ClientConfig{}, *clientEnd, clock, noInput);
    clock.advanceUs(1000);
    client.pump();

    const TransportEvent connected = nextEvent(*serverEnd);
    CHECK(connected.type == TransportEventType::Connected);
    const TransportEvent hello = nextEvent(*serverEnd);
    REQUIRE(hello.type == TransportEventType::Received);
    CHECK(hello.packet.peer == connected.packet.peer);
    CHECK(hello.packet.channel == Channel::Reliable);
    CHECK(peekType(hello.packet.view()) == MessageType::Hello);
    Hello decoded;
    REQUIRE(decode(hello.packet.view(), decoded));
    CHECK(decoded.protocolVersion == kProtocolVersion);
    CHECK(decoded.buildFingerprint == kr::core::kBuildFingerprint);

    // Contract item 4: nothing more until the client has a snapshot.
    for (int i = 0; i < 100; ++i) {
        clock.advanceUs(1000);
        client.pump();
    }
    TransportEvent more;
    CHECK_FALSE(serverEnd->poll(more));
    CHECK_FALSE(client.joined());
}

TEST_CASE("a Hello from another build or another protocol version gets Reject VersionMismatch, and no seat")
{
    // A fake client built from Wire: it says Hello itself and reads the answer.
    Hello hello;
    hello.buildFingerprint = kr::core::kBuildFingerprint;
    SUBCASE("another build")
    {
        hello.buildFingerprint ^= 1;
    }
    SUBCASE("another protocol version")
    {
        hello.protocolVersion = static_cast<uint16_t>(kProtocolVersion + 1);
    }
    SUBCASE("M5's protocol 3, whose snapshots cannot carry M6's weapons (D17)")
    {
        hello.protocolVersion = 3;
    }
    SUBCASE("v1.1's protocol 5, which has no Lock Yard (re-pin, v1.2: 6 is ours)")
    {
        hello.protocolVersion = 5;
    }

    ManualClock clock;
    LoopbackHub hub(clock);
    const std::unique_ptr<Transport> serverEnd = hub.listen();
    const std::unique_ptr<Transport> clientEnd = hub.connect();
    MatchServer server(MatchConfig{}, *serverEnd, clock);
    CHECK(nextEvent(*clientEnd).type == TransportEventType::Connected);
    REQUIRE(clientEnd->send(0, Channel::Reliable, encoded(hello)));
    clock.advanceUs(1000);
    server.pump();

    const TransportEvent answer = nextEvent(*clientEnd);
    REQUIRE(answer.type == TransportEventType::Received);
    CHECK(answer.packet.channel == Channel::Reliable);
    Reject reject;
    REQUIRE(decode(answer.packet.view(), reject));
    CHECK(reject.reason == RejectReason::VersionMismatch);

    // Contract item 2: no seat is occupied, so the match never starts and nothing else is sent.
    for (int i = 0; i < 100; ++i) {
        clock.advanceUs(1000);
        server.pump();
    }
    CHECK(server.tick() == 0);
    TransportEvent more;
    while (clientEnd->poll(more)) {
        CHECK(more.type != TransportEventType::Received);
    }
}

TEST_CASE("the handshake messages are byte-aligned little-endian, and round-trip")
{
    Hello hello;
    hello.protocolVersion = 0x0201;
    hello.buildFingerprint = 0x0A09080706050403;
    hello.clientTimeUs = 0x0E0D0C0B;
    const std::array<uint8_t, 15> helloBytes = {1,    0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
                                                0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E};
    CHECK(std::ranges::equal(encoded(hello), helloBytes));
    Hello helloBack;
    REQUIRE(decode(helloBytes, helloBack));
    CHECK(helloBack.protocolVersion == hello.protocolVersion);
    CHECK(helloBack.buildFingerprint == hello.buildFingerprint);
    CHECK(helloBack.clientTimeUs == hello.clientTimeUs);

    Welcome welcome;
    welcome.seat = 7;
    welcome.serverTick = 0x04030201;
    welcome.matchSeed = 0x0C0B0A0908070605;
    welcome.echoClientTimeUs = 0x100F0E0D;
    welcome.arenaId = 0;
    welcome.combat = true;
    welcome.matchTicks = 0x8CA0; // 600 s, the longest a decoder takes (re-pin, M7: was 0x14131211)
    // M5 (protocol 3): 24 bytes, was 18; the arena, the combat flag and the match length follow the echo.
    const std::array<uint8_t, 24> welcomeBytes = {2,    7,    0x01, 0x02, 0x03, 0x04, 0x05, 0x06,
                                                  0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E,
                                                  0x0F, 0x10, 0,    1,    0xA0, 0x8C, 0,    0};
    CHECK(std::ranges::equal(encoded(welcome), welcomeBytes));
    Welcome welcomeBack;
    REQUIRE(decode(welcomeBytes, welcomeBack));
    CHECK(welcomeBack.seat == welcome.seat);
    CHECK(welcomeBack.serverTick == welcome.serverTick);
    CHECK(welcomeBack.matchSeed == welcome.matchSeed);
    CHECK(welcomeBack.echoClientTimeUs == welcome.echoClientTimeUs);
    CHECK(welcomeBack.arenaId == welcome.arenaId);
    CHECK(welcomeBack.combat == welcome.combat);
    CHECK(welcomeBack.matchTicks == welcome.matchTicks);

    for (const RejectReason reason : {RejectReason::MatchFull, RejectReason::VersionMismatch}) {
        Reject reject;
        reject.reason = reason;
        const std::array<uint8_t, 2> rejectBytes = {3, static_cast<uint8_t>(reason)};
        CHECK(std::ranges::equal(encoded(reject), rejectBytes));
        Reject rejectBack;
        REQUIRE(decode(rejectBytes, rejectBack));
        CHECK(rejectBack.reason == reason);
    }

    CHECK(peekType(helloBytes) == MessageType::Hello);
    CHECK(peekType(welcomeBytes) == MessageType::Welcome);
    CHECK(peekType(encoded(Reject{RejectReason::MatchFull})) == MessageType::Reject);
}

TEST_CASE("the handshake decoders reject a wrong type byte, a wrong size or a value out of range")
{
    // Review Focus 2: whatever a peer sends, a decoder either returns a valid message or false, leaving its output
    // as it was.
    Welcome welcome;
    welcome.seat = 5;
    welcome.serverTick = 600;
    welcome.matchSeed = 42;
    welcome.echoClientTimeUs = 1000;
    const std::vector<uint8_t> good = encoded(welcome);
    REQUIRE(good.size() == 24); // M5: protocol 3's Welcome, which protocol 4 keeps as it is (M6 D17)
    std::vector<uint8_t> truncated(good.begin(), good.end() - 1);
    std::vector<uint8_t> extended = good;
    extended.push_back(0);
    std::vector<uint8_t> helloType = good;
    helloType[0] = static_cast<uint8_t>(MessageType::Hello);
    std::vector<uint8_t> seatEight = good;
    seatEight[1] = static_cast<uint8_t>(kr::sim::kMaxKarts);
    std::vector<uint8_t> arenaFour = good; // re-pin, v1.2: 0-3 are arenas (Lock Yard is 3), 4 is none
    arenaFour[18] = 4;
    for (const std::vector<uint8_t>& bad :
         {truncated, extended, helloType, seatEight, arenaFour, std::vector<uint8_t>{}}) {
        Welcome out;
        out.seat = 3;
        out.serverTick = 9;
        CHECK_FALSE(decode(bad, out));
        CHECK(out.seat == 3);
        CHECK(out.serverTick == 9);
    }

    Hello hello;
    hello.clientTimeUs = 77;
    const std::vector<uint8_t> helloGood = encoded(hello);
    REQUIRE(helloGood.size() == 15);
    std::vector<uint8_t> helloShort(helloGood.begin(), helloGood.end() - 1);
    std::vector<uint8_t> helloLong = helloGood;
    helloLong.push_back(0);
    std::vector<uint8_t> welcomeType = helloGood;
    welcomeType[0] = static_cast<uint8_t>(MessageType::Welcome);
    for (const std::vector<uint8_t>& bad : {helloShort, helloLong, welcomeType}) {
        Hello out;
        out.clientTimeUs = 5;
        CHECK_FALSE(decode(bad, out));
        CHECK(out.clientTimeUs == 5);
    }

    for (const uint8_t arena : {uint8_t{1}, uint8_t{2}}) { // M6 D17: Lava Isle and Sky Docks are on the wire
        std::vector<uint8_t> bytes = good;
        bytes[18] = arena;
        Welcome out;
        REQUIRE(decode(bytes, out));
        CHECK(out.arenaId == arena);
    }

    const std::array<uint8_t, 2> reasonZero = {3, 0};
    const std::array<uint8_t, 2> reasonSix = {3, 6}; // M5: 3 is BadPassword now, and 5 Kicked is the last
    const std::array<uint8_t, 1> rejectShort = {3};
    const std::array<uint8_t, 3> rejectLong = {3, 1, 0};
    const std::array<uint8_t, 2> notReject = {2, 1};
    for (const std::span<const uint8_t> bad :
         {std::span<const uint8_t>(reasonZero), std::span<const uint8_t>(reasonSix),
          std::span<const uint8_t>(rejectShort), std::span<const uint8_t>(rejectLong),
          std::span<const uint8_t>(notReject)}) {
        Reject out{RejectReason::MatchFull};
        CHECK_FALSE(decode(bad, out));
        CHECK(out.reason == RejectReason::MatchFull);
    }

    // encode never writes past its span: too small a buffer gets nothing at all.
    std::array<uint8_t, 17> small{};
    small.fill(0xAA);
    const auto untouchedFrom = [&small](std::size_t first) {
        return std::all_of(small.begin() + static_cast<std::ptrdiff_t>(first), small.end(),
                           [](uint8_t b) { return b == 0xAA; });
    };
    CHECK(encode(welcome, small) == 0);
    CHECK(encode(Reject{RejectReason::MatchFull}, std::span<uint8_t>(small).first(1)) == 0);
    CHECK(untouchedFrom(0));
    CHECK(encode(hello, small) == 15);
    CHECK(untouchedFrom(15));

    // Only the thirteen message types are types (M5: the six lobby messages); an empty packet has none.
    CHECK_FALSE(peekType({}).has_value());
    int known = 0;
    for (int value = 0; value < 256; ++value) {
        const std::array<uint8_t, 1> packet = {static_cast<uint8_t>(value)};
        if (const auto type = peekType(packet)) {
            ++known;
            CHECK(static_cast<int>(*type) == value);
        }
    }
    CHECK(known == 13);
}

TEST_CASE("the loopback hub numbers clients in connect order, delivers payloads whole, and never truncates")
{
    ManualClock clock;
    LoopbackHub hub(clock);
    const std::unique_ptr<Transport> server = hub.listen();
    const std::unique_ptr<Transport> first = hub.connect();
    const std::unique_ptr<Transport> second = hub.connect();
    REQUIRE(server.get() != nullptr);
    REQUIRE(first.get() != nullptr);
    REQUIRE(second.get() != nullptr);

    // Each client sees the server as peer 0; the server sees the clients as 1 and 2, in connect() order.
    for (Transport* client : {first.get(), second.get()}) {
        const TransportEvent connected = nextEvent(*client);
        CHECK(connected.type == TransportEventType::Connected);
        CHECK(connected.packet.peer == 0);
    }
    std::array<int, 3> connects{};
    for (int i = 0; i < 2; ++i) {
        const TransportEvent connected = nextEvent(*server);
        CHECK(connected.type == TransportEventType::Connected);
        REQUIRE(connected.packet.peer >= 1);
        REQUIRE(connected.packet.peer <= 2);
        ++connects[connected.packet.peer];
    }
    CHECK(connects[1] == 1);
    CHECK(connects[2] == 1);

    // Exactly kMaxPacketPayload bytes go through whole, tagged with the sender and the channel.
    std::vector<uint8_t> largest(kMaxPacketPayload);
    for (std::size_t i = 0; i < largest.size(); ++i) {
        largest[i] = static_cast<uint8_t>(i * 7 + 1);
    }
    CHECK(second->send(0, Channel::Snapshots, largest));
    const TransportEvent fromSecond = nextEvent(*server);
    CHECK(fromSecond.type == TransportEventType::Received);
    CHECK(fromSecond.packet.peer == 2);
    CHECK(fromSecond.packet.channel == Channel::Snapshots);
    CHECK(std::ranges::equal(fromSecond.packet.view(), largest));

    const std::array<uint8_t, 3> small = {1, 2, 3};
    CHECK(server->send(1, Channel::Inputs, small));
    const TransportEvent toFirst = nextEvent(*first);
    CHECK(toFirst.type == TransportEventType::Received);
    CHECK(toFirst.packet.peer == 0);
    CHECK(toFirst.packet.channel == Channel::Inputs);
    CHECK(std::ranges::equal(toFirst.packet.view(), small));

    // One byte too many, or an unknown peer, is refused: nothing is sent, not even a truncated packet.
    const std::vector<uint8_t> tooBig(kMaxPacketPayload + 1, 0x55);
    CHECK_FALSE(first->send(0, Channel::Inputs, tooBig));
    CHECK_FALSE(server->send(1, Channel::Reliable, tooBig));
    CHECK_FALSE(first->send(1, Channel::Inputs, small));    // a client's only peer is the server, 0
    CHECK_FALSE(server->send(0, Channel::Reliable, small)); // the server is not a client of its own
    CHECK_FALSE(server->send(3, Channel::Reliable, small)); // there is no third client
    TransportEvent none;
    CHECK_FALSE(server->poll(none));
    CHECK_FALSE(first->poll(none));
    CHECK_FALSE(second->poll(none));

    // A disconnect reaches the other end.
    first->disconnect(0);
    const TransportEvent gone = nextEvent(*server);
    CHECK(gone.type == TransportEventType::Disconnected);
    CHECK(gone.packet.peer == 1);
}

TEST_CASE("a ManualClock moves only when advanced, and a SteadyClock never goes backwards")
{
    ManualClock manual;
    const Clock& clock = manual;
    CHECK(clock.nowUs() == 0);
    manual.advanceUs(1500);
    manual.advanceUs(0);
    CHECK(clock.nowUs() == 1500);

    const SteadyClock steady;
    const int64_t before = steady.nowUs();
    const int64_t after = steady.nowUs();
    CHECK(after >= before);
}
} // TEST_SUITE("net/skeleton")
