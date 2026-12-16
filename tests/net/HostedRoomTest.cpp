// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The room on its own thread (M5 Task 4): a RoomThread on a ManualClock, and the listen host's HostedRoom on
// 127.0.0.1:0 (P11; D3, D21, B3). The remote half of the host (ENet) is wave B's, as EnetTransport is Task 1's stub
// here.
#include "core/BuildFingerprint.hpp"
#include "net/Clock.hpp"
#include "net/lobby/Discovery.hpp"
#include "net/lobby/Room.hpp"
#include "net/model/ArenaIds.hpp"
#include "net/model/Wire.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "net/transport/Transport.hpp"
#include "net/transport/UdpSocket.hpp"
#include "sim/SimTypes.hpp"
#include "sim/tools/BotHook.hpp"
#include "sim/world/ArenaDef.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace kr::net;
namespace sim = kr::sim;
namespace core = kr::core;

namespace {

template <typename M> void sendTo(Transport& end, const M& m)
{
    std::array<uint8_t, kMaxPacketPayload> buffer{};
    REQUIRE(end.send(0, Channel::Reliable, std::span<const uint8_t>(buffer).first(encode(m, buffer))));
}

Join joinMsg()
{
    Join j;
    j.buildFingerprint = core::kBuildFingerprint;
    j.name = {'h', 'o', 's', 't'};
    return j;
}

// Polls `end` until a message of type T arrives, or 10 s of real time pass.
template <typename T> std::optional<T> waitFor(Transport& end, MessageType type)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline) {
        TransportEvent e;
        while (end.poll(e)) {
            T m;
            if (e.type == TransportEventType::Received && peekType(e.packet.view()) == type &&
                decode(e.packet.view(), m)) {
                return m;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return std::nullopt;
}

// Polls `end` until Disconnected arrives, or 10 s of real time pass.
bool waitDisconnected(Transport& end)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline) {
        TransportEvent e;
        while (end.poll(e)) {
            if (e.type == TransportEventType::Disconnected) {
                return true;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

sim::SeatDriver idleDriver()
{
    return [](const sim::WorldState&, uint8_t, sim::Tick) { return sim::InputCmd{}; };
}

} // namespace

TEST_SUITE("net/hosted-room") {
TEST_CASE("a HostedRoom on 127.0.0.1:0: the host's loopback Join becomes the host, and the graph is warmed")
{
    std::atomic<int> botRequests{0};
    HostConfig cfg;
    cfg.bind = loopbackAddress(0);
    cfg.room.bots = [&botRequests](const sim::BotRequest& r) -> sim::SeatDriver {
        CHECK(r.arena != nullptr);
        ++botRequests;
        return [](const sim::WorldState&, uint8_t, sim::Tick) { return sim::InputCmd{}; };
    };
    HostedRoom hosted(cfg);
    Transport& host = hosted.hostClientTransport();
    sendTo(host, joinMsg());
    const std::optional<LobbyState> lobby = waitFor<LobbyState>(host, MessageType::LobbyState);
    REQUIRE(lobby.has_value());
    CHECK_FALSE(lobby->dedicated); // a HostedRoom is a listen host, whatever its RoomConfig said
    CHECK(lobby->you == 0);
    CHECK(lobby->slots[0].host);
    CHECK(botRequests.load() == 1); // start() warmed the first arena's graph through the factory, before the lobby
    hosted.stop();
    CHECK(hosted.report().matches == 0);
}

TEST_CASE("a HostedRoom that cannot bind throws, and P11 refuses 0.0.0.0 in the tests")
{
    HostConfig cfg;
    cfg.bind = anyAddress(0);
    CHECK_THROWS_AS(HostedRoom{cfg}, std::runtime_error);
}

TEST_CASE("B3: a loopback host never runs discovery on all interfaces")
{
    HostConfig cfg;
    cfg.bind = loopbackAddress(0);
    SUBCASE("asked for UDP 47830 on all interfaces: 127.0.0.1:0")
    {
        cfg.discovery = anyAddress(kDiscoveryPort);
        HostedRoom hosted(cfg);
        CHECK(hosted.discoveryAddress() == loopbackAddress(0));
    }
    SUBCASE("asked for none: none")
    {
        HostedRoom hosted(cfg);
        CHECK_FALSE(hosted.discoveryAddress().has_value());
    }
}

TEST_CASE("I1: a dedicated RoomThread warms every arena of its rotation, once each, before its lobby opens")
{
    ManualClock clock;
    LoopbackHub hub(clock);
    const std::unique_ptr<Transport> serverEnd = hub.listen();
    std::vector<std::string> warmed; // written on the room thread, read after stop()
    RoomConfig cfg;
    cfg.arenaRotation = {2, 0, 2, 1};
    cfg.bots = [&warmed](const sim::BotRequest& r) {
        warmed.push_back(r.arena->name);
        return idleDriver();
    };
    RoomThread thread(cfg, *serverEnd, clock);
    thread.start();
    thread.stop(); // the warm-up runs before the first pump, whenever stop() comes
    CHECK(warmed == std::vector<std::string>{arenaForId(0)->name, arenaForId(1)->name, arenaForId(2)->name});
    CHECK_FALSE(thread.report().failed);
}

TEST_CASE("M8: an exception on the room thread stops the room, not the process: its peers hear Disconnected, closed() "
          "turns true and the report says failed")
{
    ManualClock clock;
    LoopbackHub hub(clock);
    const std::unique_ptr<Transport> serverEnd = hub.listen();
    const std::unique_ptr<Transport> client = hub.connect(); // as the host's own client: connected before the start
    int throwAt = 0;
    SUBCASE("in the warm-up's graph build")
    {
        throwAt = 1;
    }
    SUBCASE("in a bot's brain at the match start")
    {
        throwAt = 2;
    }
    std::atomic<int> calls{0};
    RoomConfig cfg;
    cfg.bots = [&calls, throwAt](const sim::BotRequest&) {
        if (++calls == throwAt) {
            throw std::invalid_argument("no bot for this mesh");
        }
        return idleDriver();
    };
    RoomThread thread(cfg, *serverEnd, clock);
    thread.start();
    if (throwAt == 2) {
        sendTo(*client, joinMsg());
        REQUIRE(waitFor<LobbyState>(*client, MessageType::LobbyState).has_value());
        sendTo(*client, ReadyMsg{true}); // every human ready: the match starts, and its first bot throws
    }
    CHECK(waitDisconnected(*client));
    CHECK(thread.closed());
    thread.stop();
    CHECK(thread.report().failed);
}

TEST_CASE("a RoomThread on a ManualClock with once closes after its first match, and reports it after stop()")
{
    ManualClock clock;
    LoopbackHub hub(clock);
    const std::unique_ptr<Transport> serverEnd = hub.listen();
    const std::unique_ptr<Transport> client = hub.connect();
    RoomConfig cfg;
    cfg.once = true;
    cfg.settings.bots = false;
    cfg.settings.matchSeconds = 10;
    RoomThread thread(cfg, *serverEnd, clock);
    thread.start();
    sendTo(*client, joinMsg());
    REQUIRE(waitFor<LobbyState>(*client, MessageType::LobbyState).has_value());
    sendTo(*client, ReadyMsg{true});
    REQUIRE(waitFor<StartMatch>(*client, MessageType::StartMatch).has_value());
    Hello hello;
    hello.buildFingerprint = core::kBuildFingerprint;
    sendTo(*client, hello);
    REQUIRE(waitFor<Welcome>(*client, MessageType::Welcome).has_value());
    // 100 ms of virtual time per step is 6 ticks, within one pump's catch-up of 8.
    for (int step = 0; step < 400 && !thread.closed(); ++step) {
        clock.advanceUs(100'000);
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
    CHECK(thread.closed());
    thread.stop();
    const RoomReport report = thread.report();
    CHECK(report.matches == 1);
    CHECK(report.humans == 1);
    CHECK(report.bots == 0);
}
} // TEST_SUITE("net/hosted-room")
