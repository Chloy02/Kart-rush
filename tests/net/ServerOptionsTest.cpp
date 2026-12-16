// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// kartrush-server's command line and the exits of runServer that need no match (M5 Task 8, D12). The match itself is
// realtime/online's (OnlineRealtimeTest.cpp) and scripts/test-online.sh's.
#include "net/tools/ServerOptions.hpp"

#include "net/lobby/Discovery.hpp"
#include "net/lobby/Room.hpp"
#include "net/model/Wire.hpp"
#include "net/transport/UdpSocket.hpp"
#include "sim/tools/BotHook.hpp"

#include <array>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace kr::net;
namespace sim = kr::sim;

namespace {

std::optional<ServerOptions> parse(std::vector<std::string_view> args, std::string& error)
{
    error.clear();
    return parseServerOptions(args, error);
}

} // namespace

TEST_SUITE("net/server-options") {
TEST_CASE("the defaults are D12's: all interfaces on 47831, bots fill at normal, 8 players, 180 s, no discovery")
{
    std::string error;
    const std::optional<ServerOptions> o = parse({}, error);
    REQUIRE(o.has_value());
    CHECK(o->bind == anyAddress(kGamePort));
    CHECK(o->room.dedicated);
    CHECK(o->room.settings.bots);
    CHECK(o->room.settings.botLevel == sim::BotLevel::Normal);
    CHECK(o->room.settings.maxPlayers == 8);
    CHECK(o->room.settings.matchSeconds == 180);
    CHECK(o->room.countdownSeconds == 10);
    CHECK(o->room.arenaRotation == std::vector<uint8_t>{0});
    CHECK(o->room.password.empty());
    CHECK(o->room.firstSeed == 1);
    CHECK_FALSE(o->room.once);
    CHECK(std::string_view(o->room.serverName.data()) == "Kart Rush");
    CHECK_FALSE(o->lan);
    CHECK(o->discoveryPort == kDiscoveryPort);
    CHECK(o->reportPath.empty());
}

TEST_CASE("every flag sets its field")
{
    std::string error;
    const std::optional<ServerOptions> net =
        parse({"--port", "40000", "--bind", "127.0.0.1", "--lan", "--discovery-port", "40001", "--report", "out.json",
               "--once", "--seed", "7"},
              error);
    REQUIRE_MESSAGE(net.has_value(), error);
    CHECK(net->bind == loopbackAddress(40000));
    CHECK(net->lan);
    CHECK(net->discoveryPort == 40001);
    CHECK(net->reportPath == "out.json");
    CHECK(net->room.once);
    CHECK(net->room.firstSeed == 7);

    const std::optional<ServerOptions> room =
        parse({"--arenas", "proving-grounds,proving-grounds", "--max-players", "4", "--bots", "off", "--bot-skill",
               "hard", "--password", "secret", "--match-seconds", "20", "--countdown", "3", "--name", "Test Room"},
              error);
    REQUIRE_MESSAGE(room.has_value(), error);
    CHECK(room->room.arenaRotation == std::vector<uint8_t>{0, 0});
    CHECK(room->room.settings.maxPlayers == 4);
    CHECK_FALSE(room->room.settings.bots);
    CHECK(room->room.settings.botLevel == sim::BotLevel::Hard);
    CHECK(room->room.password == "secret");
    CHECK(room->room.settings.matchSeconds == 20);
    CHECK(room->room.countdownSeconds == 3);
    CHECK(std::string_view(room->room.serverName.data()) == "Test Room");
}

TEST_CASE("--bots: fill and 1-8 put bots in the empty seats; off and 0 leave them empty")
{
    std::string error;
    for (const std::string_view on : {"fill", "1", "8"}) {
        CAPTURE(on);
        const std::optional<ServerOptions> o = parse({"--bots", on}, error);
        REQUIRE(o.has_value());
        CHECK(o->room.settings.bots);
    }
    for (const std::string_view off : {"off", "0"}) {
        CAPTURE(off);
        const std::optional<ServerOptions> o = parse({"--bots", off}, error);
        REQUIRE(o.has_value());
        CHECK_FALSE(o->room.settings.bots);
    }
}

TEST_CASE("--port alone keeps all interfaces; --bind localhost is 127.0.0.1")
{
    std::string error;
    const std::optional<ServerOptions> port = parse({"--port", "40002"}, error);
    REQUIRE(port.has_value());
    CHECK(port->bind == anyAddress(40002));
    const std::optional<ServerOptions> local = parse({"--bind", "localhost"}, error);
    REQUIRE(local.has_value());
    CHECK(local->bind == loopbackAddress(kGamePort));
}

TEST_CASE("a bad flag or value is refused, with a message")
{
    const std::vector<std::vector<std::string_view>> bad{
        {"--bogus"},
        {"stray"},
        {"--port"},
        {"--port", "0"},
        {"--port", "65536"},
        {"--port", "-1"},
        {"--port", "4o"},
        {"--discovery-port", "0"},
        {"--arenas", "no-such-arena"}, // never lava-isle or sky-docks, which M6 adds (I8)
        {"--arenas", "proving-grounds,no-such-arena"},
        {"--arenas", ""},
        {"--arenas", "proving-grounds,"},
        {"--bots", "9"},
        {"--bots", "many"},
        {"--max-players", "0"},
        {"--max-players", "9"},
        {"--bot-skill", "expert"},
        {"--password", "123456789012345678901234567890123"}, // 33 bytes
        {"--match-seconds", "9"},
        {"--match-seconds", "601"},
        {"--countdown", "601"},
        {"--name", ""},
        {"--name", "1234567890123456789012345"}, // 25 bytes
        {"--name", "tab\there"},
        {"--seed", "x"},
        {"--report", ""},
        {"--bind", "no-such-host"}, // P11 resolves only a.b.c.d and localhost, so no test sends a DNS query
    };
    for (const std::vector<std::string_view>& args : bad) {
        std::string error;
        std::string shown;
        for (const std::string_view a : args) {
            shown += std::string(a) + ' ';
        }
        CAPTURE(shown);
        CHECK_FALSE(parse(args, error).has_value());
        CHECK_FALSE(error.empty());
    }
}

TEST_CASE("the edges that pass: a 32-byte password, 10 and 600 s, 1 and 8 players, a 24-byte name")
{
    std::string error;
    CHECK(parse({"--password", "12345678901234567890123456789012"}, error).has_value());
    CHECK(parse({"--match-seconds", "10"}, error).has_value());
    CHECK(parse({"--match-seconds", "600"}, error).has_value());
    CHECK(parse({"--max-players", "1"}, error).has_value());
    CHECK(parse({"--max-players", "8"}, error).has_value());
    CHECK(parse({"--name", "123456789012345678901234"}, error).has_value());
    CHECK(parse({"--countdown", "0"}, error).has_value());
}

TEST_CASE("runServer: --help and --version give 0, a usage error 2, a port it cannot bind 3")
{
    const sim::BotFactory none;
    CHECK(runServer(std::vector<std::string_view>{"--help"}, none) == 0);
    CHECK(runServer(std::vector<std::string_view>{"--version"}, none) == 0);
    CHECK(runServer(std::vector<std::string_view>{"--max-players", "0"}, none) == 2);
    // A port already held: ENet cannot bind it (no socket here sets SO_REUSEADDR).
    const std::unique_ptr<UdpSocket> holder = UdpSocket::open(loopbackAddress(0));
    REQUIRE(holder != nullptr);
    const std::string port = std::to_string(holder->local().port);
    CHECK(runServer(std::vector<std::string_view>{"--bind", "127.0.0.1", "--port", port}, none) == 3);
}

TEST_CASE("M8: runServer gives 4 when its room stops on an error, here a bot factory that throws")
{
    const sim::BotFactory throwing = [](const sim::BotRequest&) -> sim::SeatDriver {
        throw std::invalid_argument("no bot for this mesh");
    };
    uint16_t port = 0; // a free port: held, then let go
    {
        const std::unique_ptr<UdpSocket> probe = UdpSocket::open(loopbackAddress(0));
        REQUIRE(probe != nullptr);
        port = probe->local().port;
    }
    const std::string portText = std::to_string(port);
    const auto intHandler = std::signal(SIGINT, SIG_DFL); // runServer installs its own: put the test runner's back
    const auto termHandler = std::signal(SIGTERM, SIG_DFL);
    const int exit = runServer(std::vector<std::string_view>{"--bind", "127.0.0.1", "--port", portText}, throwing);
    std::signal(SIGINT, intHandler);
    std::signal(SIGTERM, termHandler);
    CHECK(exit == 4);
}

TEST_CASE("M3: --lan's discovery socket is on 0.0.0.0 unless the server is bound to loopback")
{
    NetAddress lan; // 192.168.1.20, a LAN address: only compared here, never opened (P11)
    const std::array<uint8_t, 4> bytes = {192, 168, 1, 20};
    std::memcpy(&lan.hostBe, bytes.data(), bytes.size());
    lan.port = kGamePort;
    REQUIRE_FALSE(lan.loopback());
    CHECK(lanDiscoveryAddress(lan, kDiscoveryPort) == anyAddress(kDiscoveryPort));
    CHECK(lanDiscoveryAddress(anyAddress(kGamePort), kDiscoveryPort) == anyAddress(kDiscoveryPort));
    CHECK(lanDiscoveryAddress(loopbackAddress(kGamePort), 40001) == loopbackAddress(40001));
}

TEST_CASE("the report: the five keys of D12, the digests as 16 hex digits")
{
    RoomReport r;
    r.matches = 1;
    r.humans = 2;
    r.bots = 6;
    r.eventsDigest = 0x0123'4567'89ab'cdefu;
    r.standingsDigest = 0xfedc'ba98'7654'3210u;
    CHECK(serverReportJson(r) == "{\n"
                                 "  \"matches\": 1,\n"
                                 "  \"humans\": 2,\n"
                                 "  \"bots\": 6,\n"
                                 "  \"events_digest\": \"0123456789abcdef\",\n"
                                 "  \"standings_digest\": \"fedcba9876543210\"\n"
                                 "}\n");
}

TEST_CASE("parseCount: all of the text, in range, no sign")
{
    CHECK(parseCount("0", 0, 5) == 0u);
    CHECK(parseCount("5", 0, 5) == 5u);
    CHECK_FALSE(parseCount("6", 0, 5).has_value());
    CHECK_FALSE(parseCount("", 0, 5).has_value());
    CHECK_FALSE(parseCount("+1", 0, 5).has_value());
    CHECK_FALSE(parseCount("1 ", 0, 5).has_value());
    CHECK_FALSE(parseCount("99999999999999999999999", 0, 5).has_value());
}
} // TEST_SUITE("net/server-options")
