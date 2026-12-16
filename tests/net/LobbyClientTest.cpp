// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M5 Task 5: the lobby client (D4) against a scripted fake server: a LoopbackHub on a ManualClock, whose server end
// sends hand-encoded lobby messages (Task 1's codecs). The real Room is Task 4's. Also a fuzz of its receive path.
#include "net/lobby/LobbyClient.hpp"

#include "core/BuildFingerprint.hpp"
#include "core/Rng.hpp"
#include "net/Clock.hpp"
#include "net/model/Wire.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "net/transport/SubTransport.hpp"
#include "net/transport/Transport.hpp"
#include "sim/SimTypes.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace kr::net;
namespace sim = kr::sim;

namespace {

using Bytes = std::vector<uint8_t>;

template <typename Message> Bytes encoded(const Message& m)
{
    std::array<uint8_t, kMaxPacketPayload> buffer{};
    const std::size_t size = encode(m, buffer);
    REQUIRE(size > 0);
    return {buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(size)};
}

template <std::size_t N> std::string_view textOf(const std::array<char, N>& text)
{
    return {text.data(), static_cast<std::size_t>(std::find(text.begin(), text.end(), '\0') - text.begin())};
}

// Swallows what is sent and delivers nothing: beneath a SubTransport the test feeds.
class NullTransport final : public Transport {
  public:
    bool send(PeerId /*peer*/, Channel /*channel*/, std::span<const uint8_t> /*payload*/) override { return true; }
    bool poll(TransportEvent& /*out*/) override { return false; }
    void disconnect(PeerId /*peer*/) override {}
};

std::vector<TransportEvent> drainEvents(Transport& end)
{
    std::vector<TransportEvent> events;
    TransportEvent event;
    while (end.poll(event)) {
        events.push_back(event);
    }
    return events;
}

// The packets due on `end`; connect and disconnect events are skipped.
std::vector<Bytes> receivedOn(Transport& end)
{
    std::vector<Bytes> packets;
    for (const TransportEvent& e : drainEvents(end)) {
        if (e.type == TransportEventType::Received) {
            const std::span<const uint8_t> v = e.packet.view();
            packets.emplace_back(v.begin(), v.end());
        }
    }
    return packets;
}

// A fake server on a hub, and one lobby client joined to it (the server sees it as peer 1). Latency 0: everything sent
// is due at once.
struct Rig {
    ManualClock clock;
    LoopbackHub hub{clock};
    std::unique_ptr<Transport> server = hub.listen();
    std::unique_ptr<Transport> clientEnd = hub.connect();
    LobbyClient client{*clientEnd, LobbyClientConfig{"alice", "secret", {4, 1, 2, 0}}, clock};

    void serverSends(const Bytes& bytes, Channel channel = Channel::Reliable)
    {
        REQUIRE(server->send(1, channel, bytes));
    }
    // Pumps the client once, then returns what reached the server.
    std::vector<Bytes> pump()
    {
        client.pump();
        return receivedOn(*server);
    }
    // Connected, the Join, then a LobbyState with these fields.
    void joinLobby(uint8_t you = 2, bool host = false, RoomPhase phase = RoomPhase::Lobby)
    {
        static_cast<void>(pump());
        LobbyState state;
        state.phase = phase;
        state.you = you;
        state.slots[you].kind = LobbySlot::Kind::Human;
        state.slots[you].host = host;
        serverSends(encoded(state));
        static_cast<void>(pump());
        REQUIRE(client.state() == LobbyClient::State::Lobby);
    }
};

StartMatch sampleStart()
{
    StartMatch s;
    s.arenaId = 0;
    s.combat = true;
    s.matchTicks = 1200;
    s.matchSeed = 0x1234'5678'9ABC'DEF0;
    s.seat = 2;
    return s;
}

bool sameStart(const StartMatch& a, const StartMatch& b)
{
    return a.arenaId == b.arenaId && a.combat == b.combat && a.matchTicks == b.matchTicks &&
           a.matchSeed == b.matchSeed && a.seat == b.seat;
}

} // namespace

TEST_SUITE("net/lobby-client") {
TEST_CASE("on Connected the client sends exactly one Join, and a LobbyState takes it from Connecting to Lobby")
{
    Rig rig;
    CHECK(rig.client.state() == LobbyClient::State::Connecting);
    CHECK_FALSE(rig.client.lobby().has_value());

    const std::vector<Bytes> sent = rig.pump();
    REQUIRE(sent.size() == 1);
    Join join;
    REQUIRE(decode(sent[0], join));
    CHECK(join.protocolVersion == kProtocolVersion);
    CHECK(join.buildFingerprint == kr::core::kBuildFingerprint);
    CHECK(textOf(join.name) == "alice");
    CHECK(textOf(join.password) == "secret");
    CHECK(join.look == KartLookBytes{4, 1, 2, 0}); // M6 D17: the config's look, as given
    CHECK(rig.pump().empty());                     // one Join, never two
    CHECK(rig.client.state() == LobbyClient::State::Connecting);

    LobbyState state;
    state.you = 3;
    state.countdownTicks = 77;
    rig.serverSends(encoded(state));
    CHECK(rig.pump().empty());
    CHECK(rig.client.state() == LobbyClient::State::Lobby);
    REQUIRE(rig.client.lobby().has_value());
    CHECK(rig.client.lobby()->you == 3);
    CHECK(rig.client.lobby()->countdownTicks == 77);
    CHECK(rig.client.closedReason().empty());
}

TEST_CASE("a name or password longer than its field is cut to it in the Join")
{
    ManualClock clock;
    LoopbackHub hub(clock);
    const std::unique_ptr<Transport> server = hub.listen();
    const std::unique_ptr<Transport> end = hub.connect();
    LobbyClient client(*end, LobbyClientConfig{std::string(40, 'n'), std::string(40, 'p')}, clock);
    client.pump();
    const std::vector<Bytes> sent = receivedOn(*server);
    REQUIRE(sent.size() == 1);
    Join join;
    REQUIRE(decode(sent[0], join));
    CHECK(std::ranges::all_of(join.name, [](char c) { return c == 'n'; }));
    CHECK(std::ranges::all_of(join.password, [](char c) { return c == 'p'; }));
}

TEST_CASE("setReady sends Ready; setSettings sends Settings only for the host in the lobby phase")
{
    Rig rig;
    LobbySettings settings;
    settings.matchSeconds = 120;
    settings.bots = false;
    settings.maxPlayers = 4;
    CHECK_FALSE(rig.client.setSettings(settings)); // no lobby yet

    rig.joinLobby(/*you=*/2, /*host=*/false);
    rig.client.setReady(true);
    std::vector<Bytes> sent = rig.pump();
    REQUIRE(sent.size() == 1);
    ReadyMsg ready;
    REQUIRE(decode(sent[0], ready));
    CHECK(ready.ready);

    CHECK_FALSE(rig.client.setSettings(settings)); // not the host
    CHECK(rig.pump().empty());

    LobbyState state = *rig.client.lobby();
    state.slots[2].host = true;
    state.phase = RoomPhase::Countdown;
    rig.serverSends(encoded(state));
    static_cast<void>(rig.pump());
    CHECK_FALSE(rig.client.setSettings(settings)); // the host, but counting down
    CHECK(rig.pump().empty());

    state.phase = RoomPhase::Lobby;
    rig.serverSends(encoded(state));
    static_cast<void>(rig.pump());
    LobbySettings outOfRange = settings;
    outOfRange.matchSeconds = 5;
    CHECK_FALSE(rig.client.setSettings(outOfRange)); // the server would refuse it, so nothing goes
    CHECK(rig.pump().empty());

    CHECK(rig.client.setSettings(settings));
    sent = rig.pump();
    REQUIRE(sent.size() == 1);
    SettingsMsg got;
    REQUIRE(decode(sent[0], got));
    CHECK(got.settings.matchSeconds == 120);
    CHECK_FALSE(got.settings.bots);
    CHECK(got.settings.maxPlayers == 4);
}

TEST_CASE("a match: StartMatch once, Connected{0} on matchTransport, only match packets routed, ReturnToLobby clears")
{
    Rig rig;
    rig.joinLobby();
    CHECK_FALSE(rig.client.takeStart().has_value());

    rig.serverSends(encoded(sampleStart()));
    static_cast<void>(rig.pump());
    CHECK(rig.client.state() == LobbyClient::State::Match);
    const std::optional<StartMatch> start = rig.client.takeStart();
    REQUIRE(start.has_value());
    CHECK(sameStart(*start, sampleStart()));
    CHECK_FALSE(rig.client.takeStart().has_value()); // once per match

    std::vector<TransportEvent> events = drainEvents(rig.client.matchTransport());
    REQUIRE(events.size() == 1);
    CHECK(events[0].type == TransportEventType::Connected);
    CHECK(events[0].packet.peer == 0);

    // Match packets go to the match, in order; a lobby message never does, and still updates lobby().
    Welcome welcome;
    welcome.seat = 2;
    const Bytes snapshot = {static_cast<uint8_t>(MessageType::Snapshot), 1, 2, 3};
    rig.serverSends(encoded(welcome));
    LobbyState during = *rig.client.lobby();
    during.phase = RoomPhase::Match;
    rig.serverSends(encoded(during));
    rig.serverSends(snapshot, Channel::Snapshots);
    static_cast<void>(rig.pump());
    CHECK(rig.client.lobby()->phase == RoomPhase::Match);
    events = drainEvents(rig.client.matchTransport());
    REQUIRE(events.size() == 2);
    CHECK(events[0].packet.channel == Channel::Reliable);
    CHECK(peekType(events[0].packet.view()) == MessageType::Welcome);
    CHECK(events[1].packet.channel == Channel::Snapshots);
    CHECK(std::ranges::equal(events[1].packet.view(), snapshot));

    // The match's sends go beneath, to the server.
    const std::array<uint8_t, 3> input = {static_cast<uint8_t>(MessageType::InputUp), 9, 9};
    CHECK(rig.client.matchTransport().send(0, Channel::Inputs, input));
    const std::vector<Bytes> up = rig.pump();
    REQUIRE(up.size() == 1);
    CHECK(std::ranges::equal(up[0], input));

    // A match packet the owner has not read yet, then ReturnToLobby: the match's queue is emptied.
    rig.serverSends(snapshot, Channel::Snapshots);
    static_cast<void>(rig.pump());
    rig.serverSends(encoded(ReturnToLobbyMsg{}));
    static_cast<void>(rig.pump());
    CHECK(rig.client.state() == LobbyClient::State::Lobby);
    CHECK(drainEvents(rig.client.matchTransport()).empty());

    // Late match packets after the match are dropped, and are not malformed.
    rig.serverSends(snapshot, Channel::Snapshots);
    static_cast<void>(rig.pump());
    CHECK(drainEvents(rig.client.matchTransport()).empty());
    CHECK(rig.client.malformedPackets() == 0);

    // The next match starts the same way.
    rig.serverSends(encoded(sampleStart()));
    static_cast<void>(rig.pump());
    CHECK(rig.client.state() == LobbyClient::State::Match);
    CHECK(rig.client.takeStart().has_value());
}

TEST_CASE("lobby messages on the wrong channel, and ones the server never sends, are malformed")
{
    Rig rig;
    rig.joinLobby();
    LobbyState state = *rig.client.lobby();
    state.countdownTicks = 5;
    rig.serverSends(encoded(state), Channel::Inputs); // the right message on the wrong channel
    rig.serverSends(encoded(ReadyMsg{true}));         // a client's message
    rig.serverSends(encoded(ReturnToLobbyMsg{}));     // not in a match
    rig.serverSends({0xEE, 1, 2});                    // an unknown type
    static_cast<void>(rig.pump());
    CHECK(rig.client.malformedPackets() == 4);
    CHECK(rig.client.lobby()->countdownTicks == 0);
    CHECK(rig.client.state() == LobbyClient::State::Lobby);
}

TEST_CASE("a Reject closes the client with its reason")
{
    const auto closedBy = [](RejectReason reason) {
        Rig rig;
        static_cast<void>(rig.pump());
        rig.serverSends(encoded(Reject{reason}));
        static_cast<void>(rig.pump());
        CHECK(rig.client.state() == LobbyClient::State::Closed);
        return std::string(rig.client.closedReason());
    };
    CHECK(closedBy(RejectReason::BadPassword) == "wrong password");
    CHECK(closedBy(RejectReason::LobbyFull) == "the server is full");
    CHECK(closedBy(RejectReason::MatchFull) == "the match is full");
    CHECK(closedBy(RejectReason::VersionMismatch) == "the server runs another version of the game");
    CHECK(closedBy(RejectReason::Kicked) == "kicked by the server");

    // Closed stays closed: a later LobbyState changes nothing.
    Rig rig;
    static_cast<void>(rig.pump());
    rig.serverSends(encoded(Reject{RejectReason::BadPassword}));
    rig.serverSends(encoded(LobbyState{}));
    static_cast<void>(rig.pump());
    CHECK(rig.client.state() == LobbyClient::State::Closed);
    CHECK_FALSE(rig.client.lobby().has_value());
    rig.client.setReady(true);
    CHECK(rig.pump().empty());
}

TEST_CASE("I1: a MatchFull in a match (the room gave the seat to a bot) returns to the lobby, still a member, for the "
          "next match")
{
    Rig rig;
    rig.joinLobby();
    rig.serverSends(encoded(sampleStart()));
    static_cast<void>(rig.pump());
    REQUIRE(rig.client.takeStart().has_value());
    REQUIRE(rig.client.state() == LobbyClient::State::Match);
    static_cast<void>(drainEvents(rig.client.matchTransport())); // its Connected{0}

    rig.serverSends(encoded(Reject{RejectReason::MatchFull}));
    static_cast<void>(rig.pump());
    CHECK(rig.client.state() == LobbyClient::State::Lobby);
    CHECK(rig.client.closedReason().empty());
    CHECK(drainEvents(rig.client.matchTransport()).empty()); // the owner drops its match client, as at ReturnToLobby
    CHECK(rig.client.malformedPackets() == 0);

    rig.client.setReady(true);
    const std::vector<Bytes> sent = rig.pump();
    REQUIRE(sent.size() == 1);
    CHECK(sent[0] == encoded(ReadyMsg{true}));
    rig.serverSends(encoded(sampleStart()));
    static_cast<void>(rig.pump());
    CHECK(rig.client.state() == LobbyClient::State::Match);
    CHECK(rig.client.takeStart().has_value());
}

TEST_CASE("Disconnected closes the client with \"lost connection\", and tells the match")
{
    Rig rig;
    rig.joinLobby();
    rig.serverSends(encoded(sampleStart()));
    static_cast<void>(rig.pump());
    static_cast<void>(drainEvents(rig.client.matchTransport()));

    rig.server->disconnect(1);
    static_cast<void>(rig.pump());
    CHECK(rig.client.state() == LobbyClient::State::Closed);
    CHECK(rig.client.closedReason() == "lost connection");
    const std::vector<TransportEvent> events = drainEvents(rig.client.matchTransport());
    REQUIRE(events.size() == 1);
    CHECK(events[0].type == TransportEventType::Disconnected);
}

TEST_CASE("a connection that never came up closes with \"could not connect\"")
{
    ManualClock clock;
    NullTransport none;
    SubTransport fed(none); // the test plays the transport: Disconnected with no Connected, as a failed ENet connect
    LobbyClient client(fed, LobbyClientConfig{"bob", ""}, clock);
    TransportEvent gone;
    gone.type = TransportEventType::Disconnected;
    fed.push(gone);
    client.pump();
    CHECK(client.state() == LobbyClient::State::Closed);
    CHECK(client.closedReason() == "could not connect to the server");
}

TEST_CASE("fuzz: 20,000 mutated packets of every type, on any channel, never crash and count as malformed")
{
    ManualClock clock;
    NullTransport none;
    SubTransport fed(none); // the test feeds the client directly
    // A mutation can make a valid Reject, which closes the client for good: then a new one takes over.
    auto client = std::make_unique<LobbyClient>(fed, LobbyClientConfig{"fuzz", ""}, clock);
    uint32_t malformed = 0, closes = 0;
    std::array<int, 4> statesSeen{}; // by LobbyClient::State

    LobbyState hostState;
    hostState.you = 1;
    hostState.slots[1] = LobbySlot{LobbySlot::Kind::Human, true, true, {}};
    const std::vector<Bytes> seeds = {encoded(Hello{}),
                                      encoded(Welcome{}),
                                      encoded(Reject{RejectReason::Kicked}),
                                      Bytes{4, 1, 2, 3, 4, 5},
                                      Bytes{5, 0, 0, 0, 0, 0, 0},
                                      Bytes{6, 1, 1, 1},
                                      Bytes{7, 9, 9},
                                      encoded(Join{}),
                                      encoded(hostState),
                                      encoded(ReadyMsg{true}),
                                      encoded(SettingsMsg{}),
                                      encoded(sampleStart()),
                                      encoded(ReturnToLobbyMsg{})};
    kr::core::Rng rng(0xF022, 5);
    for (int i = 0; i < 20'000; ++i) {
        Bytes bytes = seeds[rng.nextBelow(static_cast<uint32_t>(seeds.size()))];
        switch (rng.nextBelow(4)) {
        case 0: // truncated
            bytes.resize(rng.nextBelow(static_cast<uint32_t>(bytes.size()) + 1));
            break;
        case 1: // a byte set to anything
            bytes[rng.nextBelow(static_cast<uint32_t>(bytes.size()))] = static_cast<uint8_t>(rng.nextU32());
            break;
        case 2: // extended
            bytes.push_back(static_cast<uint8_t>(rng.nextU32()));
            break;
        default: // bit flips, the type byte included
            for (uint32_t flips = 1 + rng.nextBelow(4); flips > 0; --flips) {
                bytes[rng.nextBelow(static_cast<uint32_t>(bytes.size()))] ^=
                    static_cast<uint8_t>(1u << rng.nextBelow(8));
            }
        }
        TransportEvent e;
        e.type = TransportEventType::Received;
        e.packet.channel = static_cast<Channel>(rng.nextBelow(8) == 0 ? rng.nextBelow(3) : 0);
        e.packet.size = static_cast<uint16_t>(bytes.size());
        std::copy(bytes.begin(), bytes.end(), e.packet.bytes.begin());
        fed.push(e);
        if (i % 50 == 0) {
            TransportEvent connected;
            connected.type = TransportEventType::Connected;
            fed.push(connected);
        }
        const uint32_t before = client->malformedPackets();
        client->pump();
        static_cast<void>(drainEvents(client->matchTransport()));
        // The setters stay safe whatever the fuzz made of the state.
        client->setReady(rng.nextBelow(2) == 0);
        static_cast<void>(client->setSettings(LobbySettings{}));
        if (client->lobby()) {
            CHECK(client->lobby()->you < sim::kMaxKarts);
        }
        CHECK(client->malformedPackets() >= before);
        ++statesSeen[static_cast<std::size_t>(client->state())];
        if (client->state() == LobbyClient::State::Closed) {
            malformed += client->malformedPackets();
            ++closes;
            client = std::make_unique<LobbyClient>(fed, LobbyClientConfig{"fuzz", ""}, clock);
        }
    }
    malformed += client->malformedPackets();
    CHECK(malformed > 5'000);
    CHECK(statesSeen[static_cast<std::size_t>(LobbyClient::State::Lobby)] > 1'000); // the fuzz reached every state
    CHECK(statesSeen[static_cast<std::size_t>(LobbyClient::State::Match)] > 1'000);
    CHECK(closes > 0);
    MESSAGE("fuzz: " << malformed << " malformed, " << closes << " closes; steps in Connecting, Lobby, Match: "
                     << statesSeen[0] << ", " << statesSeen[1] << ", " << statesSeen[2]);
}
} // TEST_SUITE("net/lobby-client")
