// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The lobby's server side (M5 Task 4; D4, D6, D7, D9, D10) in virtual time: a Room over a LoopbackHub on a ManualClock,
// pumped inline, behind a MergedTransport whose second half is the host's own loopback (D3). The clients are raw: they
// send hand-encoded lobby messages, and one plays a whole match on a PredictedClient fed through a SubTransport, as the
// LobbyClient will. Bots come from a fake factory that records its requests.
#include "net/lobby/Room.hpp"

#include "core/BuildFingerprint.hpp"
#include "core/FpEnv.hpp"
#include "core/Rng.hpp"
#include "net/Clock.hpp"
#include "net/client/EventLedger.hpp"
#include "net/client/PredictedClient.hpp"
#include "net/lobby/LobbyClient.hpp"
#include "net/model/ArenaIds.hpp"
#include "net/model/InputPipeline.hpp"
#include "net/model/OnlineRules.hpp"
#include "net/model/Wire.hpp"
#include "net/server/MatchServer.hpp"
#include "net/tools/MatchDigest.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "net/transport/MergedTransport.hpp"
#include "net/transport/SubTransport.hpp"
#include "net/transport/Transport.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/tools/BotHook.hpp"
#include "sim/tools/ScriptedDriver.hpp"
#include "support/InputTestSupport.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using namespace kr::net;
namespace sim = kr::sim;
namespace core = kr::core;

namespace {

using Bytes = std::vector<uint8_t>;

template <typename M> Bytes encoded(const M& m)
{
    std::array<uint8_t, kMaxPacketPayload> buffer{};
    const std::size_t size = encode(m, buffer);
    return Bytes(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(size));
}

Join joinMsg(std::string_view name, std::string_view password = {})
{
    Join j;
    j.buildFingerprint = core::kBuildFingerprint;
    std::copy_n(name.begin(), std::min(name.size(), kNameBytes), j.name.begin());
    std::copy_n(password.begin(), std::min(password.size(), kPasswordBytes), j.password.begin());
    return j;
}

Hello helloMsg()
{
    Hello h;
    h.buildFingerprint = core::kBuildFingerprint;
    return h;
}

bool sameSettings(const LobbySettings& a, const LobbySettings& b)
{
    return a.arenaId == b.arenaId && a.matchSeconds == b.matchSeconds && a.bots == b.bots && a.botLevel == b.botLevel &&
           a.maxPlayers == b.maxPlayers;
}

// A fake BotFactory: it records each request, and its bots drive neutral or, with fireEvery, as S1's scripted driver
// firing every fireEvery ticks (a match with wrecks to digest). With slowClock set, each request takes buildUs of it,
// as a NavGraph build would.
struct FakeBots {
    struct Request {
        uint8_t seat = 0, botMask = 0;
        sim::BotLevel level{};
        uint64_t matchSeed = 0;
        sim::MatchRules rules{};
    };
    std::vector<Request> requests;
    uint16_t fireEvery = 0;
    ManualClock* slowClock = nullptr;
    int64_t buildUs = 0;

    sim::BotFactory factory()
    {
        return [this](const sim::BotRequest& r) -> sim::SeatDriver {
            CHECK(r.arena != nullptr);
            requests.push_back({r.seat, r.botMask, r.level, r.matchSeed, r.rules});
            if (slowClock != nullptr) {
                slowClock->advanceUs(buildUs);
            }
            if (fireEvery == 0) {
                return [](const sim::WorldState&, uint8_t, sim::Tick) { return sim::InputCmd{}; };
            }
            return [driver = sim::mixedDriverFor(r.seat, sim::Site::Open, fireEvery)](
                       const sim::WorldState& w, uint8_t s, sim::Tick t) mutable { return driver.think(w, s, t); };
        };
    }
};

// A raw client: it sends what a test tells it to and decodes what the room sends. play() builds a PredictedClient for
// the newest StartMatch on a SubTransport that the peer feeds with every match packet, as LobbyClient will.
struct Peer {
    explicit Peer(std::unique_ptr<Transport> e) : end(std::move(e)) {}

    template <typename M> void send(const M& m) { sendBytes(encoded(m)); }
    void sendBytes(const Bytes& bytes, Channel channel = Channel::Reliable) { end->send(0, channel, bytes); }
    void ready(bool r = true) { send(ReadyMsg{r}); }

    void play(const Clock& clock)
    {
        REQUIRE_FALSE(starts.empty());
        const StartMatch& s = starts.back();
        ClientConfig cfg;
        cfg.arena = *arenaForId(s.arenaId);
        cfg.rules = onlineRules(s);
        cfg.arenaId = s.arenaId;
        sub = std::make_unique<SubTransport>(*end);
        client = std::make_unique<PredictedClient>(
            cfg, *sub, clock, [](const sim::WorldState&, uint8_t, sim::Tick) { return sim::InputCmd{}; });
        TransportEvent connected;
        connected.type = TransportEventType::Connected;
        sub->push(connected);
    }

    void poll()
    {
        TransportEvent e;
        while (end->poll(e)) {
            if (e.type == TransportEventType::Disconnected) {
                disconnected = true;
            }
            if (e.type != TransportEventType::Received) {
                continue;
            }
            const std::span<const uint8_t> bytes = e.packet.view();
            const std::optional<MessageType> type = peekType(bytes);
            if (type == MessageType::LobbyState) {
                LobbyState s;
                REQUIRE(decode(bytes, s));
                lobby = s;
                ++lobbyStates;
            } else if (type == MessageType::StartMatch) {
                StartMatch s;
                REQUIRE(decode(bytes, s));
                starts.push_back(s);
            } else if (type == MessageType::ReturnToLobby) {
                ++returns;
                onReturn();
            } else {
                Reject r;
                Welcome w;
                if (decode(bytes, r)) {
                    reject = r.reason;
                }
                if (decode(bytes, w)) {
                    welcome = w;
                }
                if (sub) {
                    sub->push(e);
                }
            }
        }
        if (client) {
            client->pump();
            for (const LedgerAction& a : client->ledger().actions()) {
                if (a.kind == LedgerActionKind::Confirm) {
                    confirmed.insert(a.event);
                }
            }
            client->ledger().clearActions();
        }
    }

    // What the client knew of the match when the room sent everyone back: compared with the room's report.
    void onReturn()
    {
        if (!client) {
            return;
        }
        const std::vector<sim::SimEvent> events(confirmed.begin(), confirmed.end());
        finalEvents = eventsDigest(events);
        finalStandings = standingsDigest(client->confirmedMatch());
        finalSynced = client->synced();
        finalResyncs = client->stats().resyncs;
        client.reset();
        sub.reset();
    }

    std::unique_ptr<Transport> end;
    std::optional<LobbyState> lobby;
    int lobbyStates = 0;
    std::vector<StartMatch> starts;
    std::optional<Welcome> welcome;
    std::optional<RejectReason> reject;
    int returns = 0;
    bool disconnected = false;

    std::unique_ptr<SubTransport> sub;
    std::unique_ptr<PredictedClient> client;
    std::set<sim::SimEvent> confirmed;
    uint64_t finalEvents = 0, finalStandings = 0;
    bool finalSynced = false;
    uint32_t finalResyncs = 0;
};

// The room behind a MergedTransport, as a listen host's: remote peers connect through `hub` (ids 1, 2, ...), the
// host's own client through `hostHub` (ids with kMergedPeerBit).
struct RoomRig {
    ManualClock clock;
    LoopbackHub hub{clock}, hostHub{clock};
    std::unique_ptr<Transport> remoteEnd = hub.listen(), hostEnd = hostHub.listen();
    MergedTransport merged{*remoteEnd, *hostEnd};
    FakeBots bots;
    std::unique_ptr<Room> room;
    std::vector<std::unique_ptr<Peer>> peers;

    explicit RoomRig(RoomConfig cfg = {})
    {
        cfg.bots = bots.factory();
        room = std::make_unique<Room>(std::move(cfg), merged, clock);
    }

    Peer& connect(LoopbackHub& through)
    {
        peers.push_back(std::make_unique<Peer>(through.connect()));
        pump();
        return *peers.back();
    }
    Peer& connect() { return connect(hub); }

    Peer& join(std::string_view name = "P", std::string_view password = {}) { return join(hub, name, password); }

    Peer& joinHost(std::string_view name) { return join(hostHub, name, {}); }

    // A Join, then pumps until its first LobbyState or its refusal: a LobbyState goes out at most every 100 ms (M1).
    Peer& join(LoopbackHub& through, std::string_view name, std::string_view password)
    {
        Peer& p = connect(through);
        p.send(joinMsg(name, password));
        pump();
        for (int i = 0; i < 100 && !p.lobby && !p.reject && !p.disconnected; ++i) {
            pump();
        }
        return p;
    }

    void pump(int64_t us = 1000)
    {
        clock.advanceUs(us);
        room->pump();
        for (const auto& p : peers) {
            p->poll();
        }
    }

    void run(int64_t us, int64_t step = 1000)
    {
        for (int64_t t = 0; t < us; t += step) {
            pump(step);
        }
    }
};

constexpr int64_t kSecond = 1'000'000;

} // namespace

TEST_SUITE("net/room") {
TEST_CASE("a Join gets the joiner a LobbyState with its slot as `you` and its name sanitised")
{
    RoomRig rig;
    Peer& a = rig.join(" al\tice\x7f ");
    REQUIRE(a.lobby.has_value());
    CHECK(a.lobby->you == 0);
    CHECK(a.lobby->phase == RoomPhase::Lobby);
    CHECK(a.lobby->dedicated);
    CHECK_FALSE(a.lobby->password);
    CHECK(sameSettings(a.lobby->settings, LobbySettings{}));
    CHECK(a.lobby->slots[0].kind == LobbySlot::Kind::Human);
    CHECK(a.lobby->slots[0].name == PlayerName{'a', 'l', '?', 'i', 'c', 'e', '?'});
    CHECK_FALSE(a.lobby->slots[0].host); // a dedicated server has no host

    Peer& b = rig.join("bob");
    REQUIRE(b.lobby.has_value());
    CHECK(b.lobby->you == 1);
    CHECK(a.lobby->you == 0); // each recipient gets its own `you`
    CHECK(a.lobby->slots[1].kind == LobbySlot::Kind::Human);
    CHECK(a.lobby->slots[1].name == PlayerName{'b', 'o', 'b'});
    for (std::size_t s = 2; s < sim::kMaxKarts; ++s) {
        CHECK(a.lobby->slots[s].kind == LobbySlot::Kind::Empty);
    }
    CHECK(rig.room->status().humans == 2);
}

TEST_CASE("the roster carries each member's look from its Join, as sent; a bot's and an empty slot's are 0 (M6 D17)")
{
    RoomConfig cfg;
    cfg.settings.bots = true;
    RoomRig rig(cfg);
    Join j = joinMsg("ann");
    j.look = {7, 2, 1, 0xEE}; // opaque here: each game clamps what it draws (clampLook)
    Peer& a = rig.connect();
    a.send(j);
    rig.pump();
    Peer& b = rig.join("ben");
    REQUIRE(a.lobby.has_value());
    REQUIRE(b.lobby.has_value());
    for (const Peer* p : {&a, &b}) {
        CHECK(p->lobby->slots[0].look == KartLookBytes{7, 2, 1, 0xEE});
        CHECK(p->lobby->slots[1].look == KartLookBytes{});
        CHECK(p->lobby->slots[5].look == KartLookBytes{});
    }
}

TEST_CASE("a wrong password gets Reject BadPassword, then a disconnect; the right one joins")
{
    RoomConfig cfg;
    cfg.password = "secret";
    RoomRig rig(cfg);
    Peer& wrong = rig.join("w", "secreT");
    Peer& none = rig.join("n");
    rig.pump();
    for (const Peer* p : {&wrong, &none}) {
        CHECK(p->reject == RejectReason::BadPassword);
        CHECK(p->disconnected);
        CHECK_FALSE(p->lobby.has_value());
    }
    Peer& right = rig.join("r", "secret");
    REQUIRE(right.lobby.has_value());
    CHECK(right.lobby->you == 0);
    CHECK(right.lobby->password);
    CHECK(rig.room->status().password);
}

TEST_CASE("a ninth human, or one over maxPlayers, gets Reject LobbyFull")
{
    RoomConfig cfg;
    int seats = 8;
    SUBCASE("eight seats") {}
    SUBCASE("maxPlayers 3")
    {
        cfg.settings.maxPlayers = 3;
        seats = 3;
    }
    RoomRig rig(cfg);
    for (int i = 0; i < seats; ++i) {
        const Peer& p = rig.join();
        REQUIRE(p.lobby.has_value());
        CHECK(p.lobby->you == i);
    }
    Peer& extra = rig.join();
    rig.pump();
    CHECK(extra.reject == RejectReason::LobbyFull);
    CHECK(extra.disconnected);
    CHECK_FALSE(extra.lobby.has_value());
}

TEST_CASE("another version's or build's Join gets Reject VersionMismatch, read before its size (I7)")
{
    RoomRig rig;
    Peer& p = rig.connect();
    Bytes bytes = encoded(joinMsg("v"));
    const auto later = static_cast<uint8_t>(kProtocolVersion + 1); // the version's low byte; its high byte is 0
    SUBCASE("protocol 4, at today's size")
    {
        bytes[1] = later;
    }
    SUBCASE("a longer protocol-4 Join")
    {
        bytes[1] = later;
        bytes.resize(80, 0xAB);
    }
    SUBCASE("a shorter protocol-2 Join")
    {
        bytes[1] = 2;
        bytes.resize(20);
    }
    SUBCASE("another build")
    {
        bytes[3] ^= 1;
    }
    p.sendBytes(bytes);
    rig.pump();
    rig.pump();
    CHECK(p.reject == RejectReason::VersionMismatch);
    CHECK(p.disconnected);
    CHECK_FALSE(p.lobby.has_value());
}

TEST_CASE("a Hello from a peer that has not joined (a v0.5 client) gets Reject VersionMismatch, not silence")
{
    RoomRig rig;
    Peer& old = rig.connect();
    old.send(helloMsg());
    rig.pump();
    CHECK(old.reject == RejectReason::VersionMismatch);
    CHECK_FALSE(old.welcome.has_value());
}

TEST_CASE("a peer with no Join 5 s after it connected is disconnected, and a member is not")
{
    RoomRig rig;
    Peer& silent = rig.connect();
    Peer& member = rig.join();
    rig.run(4'900'000, 100'000);
    CHECK_FALSE(silent.disconnected);
    rig.run(200'000, 100'000);
    CHECK(silent.disconnected);
    CHECK_FALSE(silent.reject.has_value());
    CHECK_FALSE(member.disconnected);
}

TEST_CASE("one ready human starts the countdown: 10 s on a dedicated server, 3 s for a host")
{
    RoomConfig cfg;
    int64_t countdownUs = 10 * kSecond;
    SUBCASE("dedicated") {}
    SUBCASE("host")
    {
        cfg.dedicated = false;
        countdownUs = 3 * kSecond;
    }
    RoomRig rig(cfg);
    Peer& a = rig.join("a");
    Peer& b = rig.join("b");
    rig.run(100'000); // 100 ms since the joins' LobbyState, so the next one goes at once (M1)
    a.ready();
    rig.pump();
    CHECK(rig.room->phase() == RoomPhase::Countdown);
    REQUIRE(b.lobby.has_value());
    CHECK(b.lobby->phase == RoomPhase::Countdown);
    CHECK(b.lobby->slots[0].ready);
    CHECK_FALSE(b.lobby->slots[1].ready);
    CHECK(b.lobby->countdownTicks == countdownUs * sim::kTickHz / kSecond);
    rig.run(countdownUs - 2'000);
    CHECK(rig.room->phase() == RoomPhase::Countdown);
    CHECK(b.lobby->countdownTicks == 60); // re-sent once a second as it runs down: the last at 1 s left
    CHECK(a.starts.empty());
    rig.run(3'000);
    CHECK(rig.room->phase() == RoomPhase::Match);
    CHECK(a.starts.size() == 1);
    CHECK(b.starts.size() == 1);
}

TEST_CASE("the countdown stops when nobody is ready any more")
{
    RoomRig rig;
    Peer& a = rig.join();
    Peer& b = rig.join();
    a.ready();
    rig.pump();
    REQUIRE(rig.room->phase() == RoomPhase::Countdown);
    a.ready(false);
    rig.pump();
    CHECK(rig.room->phase() == RoomPhase::Lobby);
    CHECK(b.lobby->phase == RoomPhase::Lobby);
    rig.run(11 * kSecond, 100'000);
    CHECK(a.starts.empty());
}

TEST_CASE("every human ready starts the match at once")
{
    RoomRig rig;
    Peer& a = rig.join();
    Peer& b = rig.join();
    a.ready();
    rig.pump();
    b.ready();
    rig.pump();
    CHECK(rig.room->phase() == RoomPhase::Match);
    CHECK(a.starts.size() == 1);
    CHECK(b.starts.size() == 1);
}

TEST_CASE("the start: StartMatch per member, bots in exactly the empty seats, and each Hello in its reservation")
{
    RoomConfig cfg;
    cfg.settings.matchSeconds = 30;
    cfg.settings.botLevel = sim::BotLevel::Hard;
    cfg.firstSeed = 41;
    RoomRig rig(cfg);
    Peer& a = rig.join("a");    // slot 0
    Peer& gone = rig.join("g"); // slot 1, gone before the start
    Peer& c = rig.join("c");    // slot 2
    gone.end->disconnect(0);
    rig.run(100'000); // a LobbyState within 100 ms (M1)
    REQUIRE(a.lobby->slots[1].kind == LobbySlot::Kind::Empty);
    a.ready();
    c.ready();
    rig.pump();
    REQUIRE(rig.room->phase() == RoomPhase::Match);
    REQUIRE(a.starts.size() == 1);
    REQUIRE(c.starts.size() == 1);
    CHECK(a.starts[0].seat == 0);
    CHECK(c.starts[0].seat == 2);
    for (const Peer* p : {&a, &c}) {
        const StartMatch& s = p->starts[0];
        CHECK(s.arenaId == 0);
        CHECK(s.combat);
        CHECK(s.matchTicks == 30 * sim::kTickHz);
        CHECK(s.matchSeed == 41);
    }
    const std::array<uint8_t, 6> botSeats{1, 3, 4, 5, 6, 7};
    REQUIRE(rig.bots.requests.size() == botSeats.size());
    for (std::size_t i = 0; i < botSeats.size(); ++i) {
        const FakeBots::Request& r = rig.bots.requests[i];
        CHECK(r.seat == botSeats[i]);
        CHECK(r.botMask == 0b1111'1010);
        CHECK(r.level == sim::BotLevel::Hard);
        CHECK(r.matchSeed == 41);
        CHECK(r.rules.combat);
        CHECK(r.rules.matchTicks == 30 * sim::kTickHz);
    }
    rig.run(100'000); // a LobbyState within 100 ms (M1)
    REQUIRE(a.lobby.has_value());
    CHECK(a.lobby->phase == RoomPhase::Match);
    for (const uint8_t s : botSeats) {
        CHECK(a.lobby->slots[s].kind == LobbySlot::Kind::Bot);
    }
    CHECK(a.lobby->slots[2].kind == LobbySlot::Kind::Human);

    REQUIRE(rig.room->match() != nullptr);
    CHECK_FALSE(rig.room->match()->started()); // the members have not said Hello
    c.send(helloMsg());
    rig.pump();
    REQUIRE(c.welcome.has_value());
    CHECK(c.welcome->seat == 2);
    CHECK(c.welcome->arenaId == 0);
    CHECK(c.welcome->combat);
    CHECK(c.welcome->matchTicks == 30 * sim::kTickHz);
    CHECK(c.welcome->matchSeed == 41);
    a.send(helloMsg());
    rig.pump();
    REQUIRE(a.welcome.has_value());
    CHECK(a.welcome->seat == 0);
    CHECK(rig.room->match()->started());

    // A newcomer waits in the lobby, and the match refuses its Hello.
    Peer& late = rig.join("late");
    REQUIRE(late.lobby.has_value());
    CHECK(late.lobby->phase == RoomPhase::Match);
    CHECK(late.lobby->you == 1);
    CHECK(late.starts.empty());
    late.send(helloMsg());
    rig.pump();
    CHECK(late.reject == RejectReason::MatchFull);
    CHECK_FALSE(late.welcome.has_value());
}

TEST_CASE("a member that never says Hello has its seat taken by a bot after 5 s, and the match starts")
{
    RoomConfig cfg;
    bool bots = true;
    SUBCASE("bots on") {}
    SUBCASE("bots off: the seat idles")
    {
        cfg.settings.bots = false;
        bots = false;
    }
    RoomRig rig(cfg);
    Peer& a = rig.join();
    Peer& b = rig.join();
    a.ready();
    b.ready();
    rig.pump();
    REQUIRE(rig.room->phase() == RoomPhase::Match);
    a.send(helloMsg());
    rig.pump();
    REQUIRE(a.welcome.has_value());
    CHECK(rig.bots.requests.size() == (bots ? 6u : 0u));
    rig.run(4'900'000, 100'000);
    CHECK_FALSE(rig.room->match()->started());
    rig.run(200'000, 100'000);
    CHECK(rig.room->match()->started());
    if (bots) {
        REQUIRE(rig.bots.requests.size() == 7);
        CHECK(rig.bots.requests.back().seat == 1);
        CHECK(rig.bots.requests.back().botMask == 0b1111'1110);
    } else {
        CHECK(rig.bots.requests.empty());
    }
    b.send(helloMsg());
    rig.pump();
    CHECK(b.reject == RejectReason::MatchFull);
}

TEST_CASE("a whole match: a leaver's seat runs on, ReturnToLobby 13 s after the end, the digests, then the next match")
{
    RoomConfig cfg;
    cfg.settings.matchSeconds = 10;
    cfg.arenaRotation = {0, 0}; // shortcut: id 0 is the only arena until M6 adds 1 and 2
    cfg.firstSeed = 7;
    RoomRig rig(cfg);
    rig.bots.fireEvery = 15;
    Peer& a = rig.join("a");
    Peer& b = rig.join("b");
    a.ready();
    b.ready();
    rig.pump();
    REQUIRE(a.starts.size() == 1);
    const sim::Tick matchTicks = a.starts[0].matchTicks;
    a.play(rig.clock);
    b.send(helloMsg());
    rig.run(2 * kSecond);
    REQUIRE(rig.room->match() != nullptr);
    REQUIRE(rig.room->match()->started());
    b.end->disconnect(0); // its seat idles to the end (M1's contract item 7)

    int64_t endUs = -1;
    for (int guard = 0; a.returns == 0; ++guard) {
        REQUIRE(guard < 40'000);
        rig.pump();
        if (endUs < 0 && rig.room->match() != nullptr && rig.room->match()->tick() >= matchTicks) {
            endUs = rig.clock.nowUs();
        }
    }
    REQUIRE(endUs > 0);
    CHECK(rig.clock.nowUs() - endUs >= 13 * kSecond);
    CHECK(rig.clock.nowUs() - endUs <= 13 * kSecond + 1'000);
    CHECK(rig.room->phase() == RoomPhase::Lobby);
    CHECK(rig.room->match() == nullptr);
    CHECK_FALSE(rig.room->closed());

    CHECK(a.finalSynced);
    CHECK(a.finalResyncs == 0);
    CHECK(a.confirmed.size() > 0); // the bots fired: the digest is not of an empty match
    const RoomReport report = rig.room->report();
    CHECK(report.matches == 1);
    CHECK(report.humans == 2);
    CHECK(report.bots == 6);
    CHECK(report.eventsDigest == a.finalEvents);
    CHECK(report.standingsDigest == a.finalStandings);

    REQUIRE(a.lobby.has_value());
    CHECK(a.lobby->phase == RoomPhase::Lobby);
    CHECK_FALSE(a.lobby->slots[0].ready);
    CHECK(a.lobby->slots[1].kind == LobbySlot::Kind::Empty);
    a.ready();
    rig.pump();
    REQUIRE(a.starts.size() == 2);
    CHECK(a.starts[1].matchSeed == 8);
    CHECK(a.starts[1].arenaId == cfg.arenaRotation[1]);
}

TEST_CASE("M7 (M5 review M10): a dedicated server ends its match when the last human in it leaves; a newcomer plays")
{
    RoomConfig cfg;
    cfg.settings.matchSeconds = 600;
    RoomRig rig(cfg);
    Peer& a = rig.join("a");
    Peer& b = rig.join("b");
    a.ready();
    b.ready();
    rig.pump();
    REQUIRE(rig.room->phase() == RoomPhase::Match);
    a.send(helloMsg());
    b.send(helloMsg());
    rig.run(kSecond);
    REQUIRE(rig.room->match()->started());
    Peer& c = rig.join("c"); // a newcomer waits in the lobby
    REQUIRE(c.lobby.has_value());
    a.end->disconnect(0);
    rig.run(kSecond);
    CHECK(rig.room->phase() == RoomPhase::Match); // b still plays
    b.end->disconnect(0);
    rig.pump();
    rig.pump();
    CHECK(rig.room->phase() == RoomPhase::Lobby);
    CHECK(rig.room->match() == nullptr);
    CHECK(rig.room->report().matches == 1);
    c.ready(); // the only human, ready: the next match starts at once
    rig.pump();
    rig.pump();
    CHECK(c.starts.size() == 1);
}

TEST_CASE("with once, the room closes at its first match's ReturnToLobby and starts no other")
{
    RoomConfig cfg;
    cfg.once = true;
    cfg.settings.bots = false;
    cfg.settings.matchSeconds = 10;
    RoomRig rig(cfg);
    Peer& a = rig.join();
    a.ready();
    rig.pump();
    a.send(helloMsg());
    for (int guard = 0; a.returns == 0; ++guard) {
        REQUIRE(guard < 3'000);
        CHECK_FALSE(rig.room->closed());
        rig.pump(10'000);
    }
    CHECK(rig.room->closed());
    const RoomReport report = rig.room->report();
    CHECK(report.matches == 1);
    CHECK(report.humans == 1);
    CHECK(report.bots == 0);
    CHECK(report.ownerThreadViolations == 0);
    a.ready();
    rig.run(kSecond, 100'000);
    CHECK(a.starts.size() == 1);
}

TEST_CASE("the report sums its matches' owner-thread violations: a match built on one thread and run on another")
{
    RoomConfig cfg;
    cfg.once = true;
    cfg.settings.bots = false;
    cfg.settings.matchSeconds = 10;
    RoomRig rig(cfg);
    Peer& a = rig.join();
    a.ready();
    std::thread([&rig] {
        const core::ScopedSimFpState fpState;
        rig.pump(); // every human is ready: the match, and its physics world, are built on this thread
    }).join();
    REQUIRE(rig.room->match() != nullptr);
    a.send(helloMsg());
    for (int guard = 0; a.returns == 0; ++guard) {
        REQUIRE(guard < 3'000);
        rig.pump(10'000);
    }
    CHECK(rig.room->match() == nullptr);
    CHECK(rig.room->report().ownerThreadViolations > 0);
}

TEST_CASE("in host mode the first loopback joiner is the host, and only its Settings, in the lobby phase, count")
{
    RoomConfig cfg;
    cfg.dedicated = false;
    RoomRig rig(cfg);
    Peer& remote = rig.join("remote");
    Peer& host = rig.joinHost("host");
    REQUIRE(host.lobby.has_value());
    CHECK(host.lobby->you == 1);
    CHECK(host.lobby->slots[1].host);
    CHECK_FALSE(host.lobby->slots[0].host);
    CHECK_FALSE(host.lobby->dedicated);

    LobbySettings s;
    s.matchSeconds = 120;
    s.bots = false;
    s.botLevel = sim::BotLevel::Easy;
    s.maxPlayers = 4;
    host.send(SettingsMsg{s});
    rig.run(100'000); // a LobbyState within 100 ms (M1)
    CHECK(sameSettings(remote.lobby->settings, s));
    CHECK(rig.room->status().maxPlayers == 4);

    const uint32_t before = rig.room->report().malformed;
    LobbySettings other = s;
    other.matchSeconds = 300;
    remote.send(SettingsMsg{other}); // not the host
    rig.pump();
    CHECK(remote.lobby->settings.matchSeconds == 120);
    CHECK(rig.room->report().malformed == before + 1);

    Bytes outOfRange = encoded(SettingsMsg{other});
    outOfRange[2] = 0x59; // matchSeconds 601, little-endian
    outOfRange[3] = 0x02;
    host.sendBytes(outOfRange);
    rig.pump();
    CHECK(remote.lobby->settings.matchSeconds == 120);
    CHECK(rig.room->report().malformed == before + 2);

    remote.ready();
    rig.pump();
    REQUIRE(rig.room->phase() == RoomPhase::Countdown);
    host.send(SettingsMsg{other}); // not the lobby phase
    rig.pump();
    CHECK(remote.lobby->settings.matchSeconds == 120);
    CHECK(rig.room->report().malformed == before + 3);
}

TEST_CASE("a dedicated server takes no Settings: they are ignored and counted")
{
    RoomRig rig;
    Peer& a = rig.joinHost("loopback"); // even through the host's half: a dedicated room has no host
    LobbySettings s;
    s.matchSeconds = 120;
    a.send(SettingsMsg{s});
    rig.pump();
    REQUIRE(a.lobby.has_value());
    CHECK_FALSE(a.lobby->slots[0].host);
    CHECK(a.lobby->settings.matchSeconds == 180);
    CHECK(rig.room->report().malformed == 1);
}

TEST_CASE("more than 100 malformed packets from one peer get Reject Kicked and a disconnect")
{
    RoomRig rig;
    Peer& a = rig.join("a");
    Peer& b = rig.join("b");
    for (int i = 0; i < 100; ++i) {
        a.sendBytes({0xEE});
    }
    rig.pump();
    CHECK_FALSE(a.disconnected);
    CHECK_FALSE(a.reject.has_value());
    a.sendBytes({0xEE});
    rig.pump();
    rig.pump();
    CHECK(a.reject == RejectReason::Kicked);
    CHECK(a.disconnected);
    CHECK(rig.room->report().kicked == 1);
    CHECK(rig.room->report().malformed == 101);
    rig.run(100'000); // a LobbyState within 100 ms (M1)
    CHECK(b.lobby->slots[0].kind == LobbySlot::Kind::Empty);
}

TEST_CASE("fuzz: 20,000 mutated lobby and match packets from a member and a stranger crash nothing, and are counted")
{
    RoomConfig cfg;
    cfg.malformedKickThreshold = std::numeric_limits<uint32_t>::max();
    cfg.joinDeadlineSeconds = 3600;
    cfg.settings.matchSeconds = 10;
    RoomRig rig(cfg);
    Peer& member = rig.join("m");
    Peer& stranger = rig.connect();

    InputUpMsg up;
    up.inputs = kr::test::runOf(3, {kr::test::cmd(10, 100)});
    up.ackedSnapshot = 2;
    LobbyState lobby;
    lobby.slots[0].kind = LobbySlot::Kind::Human;
    StartMatch start;
    start.matchTicks = 600;
    const std::vector<Bytes> seeds = {encoded(helloMsg()),
                                      encoded(Welcome{}),
                                      encoded(Reject{RejectReason::MatchFull}),
                                      encoded(up),
                                      encoded(InputRelayMsg{}),
                                      Bytes{static_cast<uint8_t>(MessageType::Snapshot), 1, 2, 3, 4, 5, 6, 7, 8},
                                      Bytes{static_cast<uint8_t>(MessageType::SnapshotPart), 9, 8, 7, 6, 5},
                                      encoded(lobby),
                                      encoded(ReadyMsg{true}),
                                      encoded(ReadyMsg{false}),
                                      encoded(SettingsMsg{}),
                                      encoded(start),
                                      encoded(ReturnToLobbyMsg{}),
                                      encoded(joinMsg("j"))}; // last: the stranger never sends a Join's seed
    for (const Bytes& seed : seeds) {
        REQUIRE_FALSE(seed.empty());
    }
    core::Rng rng(0x2004, 4);
    for (int i = 0; i < 20'000; ++i) {
        const bool fromMember = rng.nextBelow(2) == 0;
        const auto choices = static_cast<uint32_t>(seeds.size() - (fromMember ? 0 : 1));
        Bytes bytes = seeds[rng.nextBelow(choices)];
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
            break;
        }
        const auto channel = static_cast<Channel>(rng.nextBelow(3));
        (fromMember ? member : stranger).sendBytes(bytes, channel);
        if (i % 10 == 9) {
            rig.pump(5'000);
        }
    }
    rig.pump();
    // A mutated Ready started a match, so the member's half also fuzzed the MatchServer's receive path, which counts
    // its own.
    REQUIRE(rig.room->match() != nullptr);
    CHECK(rig.room->match()->started());
    REQUIRE_FALSE(rig.room->match()->linkStats().empty());
    CHECK(rig.room->match()->linkStats()[0].malformedPackets > 0);
    CHECK(rig.room->report().malformed > 2'000);
    CHECK(rig.room->report().kicked == 0);
    Peer& fresh = rig.join("fresh");
    CHECK(fresh.lobby.has_value()); // the room still answers
    CHECK_FALSE(fresh.reject.has_value());
}

TEST_CASE("M1: a member toggling Ready every millisecond gets the room to send at most 10 LobbyStates a second, and "
          "the newest state within 100 ms")
{
    RoomRig rig;
    Peer& a = rig.join("a");
    Peer& b = rig.join("b");
    rig.run(100'000);
    const int before = b.lobbyStates;
    for (int i = 0; i < 1000; ++i) { // 1 s; each toggle flips the phase between Lobby and Countdown too
        a.ready(i % 2 == 0);
        rig.pump();
    }
    CHECK(b.lobbyStates - before >= 9); // coalesced, not dropped
    CHECK(b.lobbyStates - before <= 11);
    a.ready(true); // the last word
    rig.run(100'000);
    REQUIRE(b.lobby.has_value());
    CHECK(b.lobby->slots[0].ready);
    CHECK(b.lobby->phase == RoomPhase::Countdown);
    CHECK(rig.room->report().malformed == 0);
}

TEST_CASE("I1: building the bots' brains, however slow, does not eat the members' 5 s Hello window")
{
    RoomRig rig;
    Peer& a = rig.join("a");
    Peer& b = rig.join("b");
    rig.bots.slowClock = &rig.clock;
    rig.bots.buildUs = kSecond; // 6 bots: the start takes 6 s
    a.ready();
    b.ready();
    rig.pump();
    REQUIRE(rig.room->phase() == RoomPhase::Match);
    REQUIRE(a.starts.size() == 1);
    REQUIRE(b.starts.size() == 1);
    REQUIRE(rig.bots.requests.size() == 6);
    rig.bots.slowClock = nullptr;
    rig.run(4'800'000, 100'000); // 4.8 s after the StartMatch went out
    CHECK_FALSE(rig.room->match()->started());
    CHECK(rig.bots.requests.size() == 6); // neither member's seat has gone to a bot
    a.send(helloMsg());
    b.send(helloMsg());
    rig.pump();
    CHECK(a.welcome.has_value());
    CHECK(b.welcome.has_value());
    CHECK_FALSE(a.reject.has_value());
    CHECK_FALSE(b.reject.has_value());
    CHECK(rig.room->match()->started());
}

TEST_CASE("I1: a member whose Hello comes too late sits that match out in the lobby, then readies and plays the next")
{
    RoomConfig cfg;
    cfg.settings.matchSeconds = 10;
    cfg.resultsSeconds = 1;
    RoomRig rig(cfg);
    Peer& a = rig.join("a");
    const std::unique_ptr<Transport> slowEnd = rig.hub.connect();
    LobbyClient slow(*slowEnd, LobbyClientConfig{"slow", ""}, rig.clock);
    const auto pump = [&](int64_t us) {
        rig.pump(us);
        slow.pump();
    };
    for (int i = 0; i < 200 && slow.state() != LobbyClient::State::Lobby; ++i) {
        pump(1'000);
    }
    REQUIRE(slow.state() == LobbyClient::State::Lobby);
    a.ready();
    slow.setReady(true);
    pump(1'000);
    pump(1'000);
    REQUIRE(rig.room->phase() == RoomPhase::Match);
    const std::optional<StartMatch> first = slow.takeStart();
    REQUIRE(first.has_value());
    a.send(helloMsg());
    for (int i = 0; i < 51; ++i) { // the slow member's game says nothing for 5.1 s: a bot takes its seat
        pump(100'000);
    }
    REQUIRE(rig.room->match()->started());
    // Then its match client's Hello: MatchFull, and the member is back in the lobby, not closed.
    std::array<uint8_t, kMaxPacketPayload> buffer{};
    REQUIRE(slow.matchTransport().send(0, Channel::Reliable,
                                       std::span<const uint8_t>(buffer).first(encode(helloMsg(), buffer))));
    pump(1'000);
    pump(1'000);
    CHECK(slow.state() == LobbyClient::State::Lobby);
    CHECK(slow.closedReason().empty());
    for (int guard = 0; a.returns == 0; ++guard) {
        REQUIRE(guard < 3'000);
        pump(10'000);
    }
    REQUIRE(rig.room->phase() == RoomPhase::Lobby);
    CHECK(slow.state() == LobbyClient::State::Lobby);
    a.ready();
    slow.setReady(true); // still a member, so its Ready counts: every human ready starts the next match at once
    pump(1'000);
    pump(1'000);
    CHECK(rig.room->phase() == RoomPhase::Match);
    CHECK(slow.state() == LobbyClient::State::Match);
    const std::optional<StartMatch> next = slow.takeStart();
    REQUIRE(next.has_value());
    CHECK(next->seat == first->seat);
}
} // TEST_SUITE("net/room")
