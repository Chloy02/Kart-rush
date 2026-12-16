// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// An online match in one process, on the wall clock (M5 Task 8, D13): a dedicated RoomThread on a real EnetTransport
// at 127.0.0.1:0 (P11), and --net-client runs, each on its own thread with a real bot. Each client must finish the
// match synced with no resync, and its digests must equal the room's: what scripts/test-online.sh then checks across
// processes and platforms (D18).
#include "bots/BotFactory.hpp"
#include "net/Clock.hpp"
#include "net/lobby/Room.hpp"
#include "net/tools/MatchDigest.hpp"
#include "net/tools/NetClient.hpp"
#include "net/transport/EnetTransport.hpp"
#include "net/transport/UdpSocket.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "support/Realtime.hpp"

#include <chrono>
#include <cstddef>
#include <doctest/doctest.h>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <vector>

using namespace kr::net;

TEST_SUITE("realtime/online") {
TEST_CASE("a dedicated room on ENet and --net-client runs: each finishes synced, with the room's digests")
{
    KR_REALTIME_ONLY();
#ifdef KR_SANITIZE
    constexpr std::size_t kClients = 1; // the sanitizer build is Debug, Jolt included: one client, the shortest match
    constexpr uint16_t kMatchSeconds = 10; // the wire's minimum: a 5 s LobbyState is malformed and never readies
#else
    constexpr std::size_t kClients = 2;
    constexpr uint16_t kMatchSeconds = 10;
#endif
    SteadyClock clock;
    EnetLimits limits;
    limits.peers = std::size_t{kr::sim::kMaxKarts} + 2;
    const std::unique_ptr<EnetTransport> enet = EnetTransport::listen(loopbackAddress(0), limits);
    REQUIRE(enet != nullptr);

    RoomConfig cfg;
    cfg.once = true;
    cfg.countdownSeconds = 1;
    cfg.resultsSeconds = 3; // D6's 13 s is the game's; every event is confirmed within 1.5 s of its tick
    cfg.settings.matchSeconds = kMatchSeconds;
    cfg.bots = kr::bots::botFactory();
    cfg.gamePort = enet->localPort();
    RoomThread room(cfg, *enet, clock);
    room.start();

    std::vector<NetClientReport> reports(kClients);
    std::vector<std::thread> clients;
    for (std::size_t i = 0; i < kClients; ++i) {
        clients.emplace_back([&reports, i, port = enet->localPort()] {
            NetClientOptions o;
            o.address = "127.0.0.1";
            o.port = port;
            o.name = "CLIENT " + std::to_string(i + 1);
            o.readyWhen = static_cast<uint8_t>(kClients); // both in one match, however the threads start
            o.seconds = 90;
            reports[i] = runNetClient(o, kr::bots::botFactory());
        });
    }
    for (std::thread& t : clients) {
        t.join();
    }
    // The clients end at their ReturnToLobby; the room closes as it sends them.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!room.closed() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(room.closed());
    room.stop();
    const RoomReport server = room.report();
    CHECK(server.matches == 1);
    CHECK(server.humans == kClients);
    CHECK(server.bots == kr::sim::kMaxKarts - kClients);
#ifndef KR_SANITIZE
    // Not vacuous: in 10 s eight bots pick up loot, so the digests cover events, not an empty match.
    CHECK(server.eventsDigest != eventsDigest(std::span<const kr::sim::SimEvent>{}));
#endif

    for (const NetClientReport& r : reports) {
        CAPTURE(r.toJson());
        CHECK(r.ok());
        CHECK(r.synced);
        CHECK(r.matchOver);
        CHECK(r.resyncs == 0);
        CHECK(r.eventsDigest == server.eventsDigest);
        CHECK(r.standingsDigest == server.standingsDigest);
    }
}
} // TEST_SUITE("realtime/online")
