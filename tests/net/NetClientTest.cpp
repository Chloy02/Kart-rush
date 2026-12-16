// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// kartrush --net-client's command line and report (M5 Task 8, D13). Its match is realtime/online's
// (OnlineRealtimeTest.cpp) and scripts/test-online.sh's.
#include "net/tools/NetClient.hpp"

#include "net/lobby/Discovery.hpp"
#include "net/lobby/Room.hpp"
#include "sim/tools/BotHook.hpp"

#include <doctest/doctest.h>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace kr::net;
namespace sim = kr::sim;

namespace {

std::optional<NetClientOptions> parse(std::vector<std::string_view> args, std::string& error)
{
    error.clear();
    return parseNetClientOptions(args, error);
}

} // namespace

TEST_SUITE("net/net-client") {
TEST_CASE("the defaults: the address's game port, ready at once, a normal bot, 600 s")
{
    std::string error;
    const std::optional<NetClientOptions> o = parse({"127.0.0.1"}, error);
    REQUIRE_MESSAGE(o.has_value(), error);
    CHECK(o->address == "127.0.0.1");
    CHECK(o->port == kGamePort);
    CHECK_FALSE(o->host);
    CHECK(o->name == "BOT");
    CHECK(o->password.empty());
    CHECK(o->botLevel == sim::BotLevel::Normal);
    CHECK(o->readyWhen == 1);
    CHECK(o->seconds == 600);
    CHECK(o->reportPath.empty());
}

TEST_CASE("ADDRESS:PORT, or --port, names the server's port")
{
    std::string error;
    const std::optional<NetClientOptions> inlinePort = parse({"localhost:40000"}, error);
    REQUIRE(inlinePort.has_value());
    CHECK(inlinePort->address == "localhost");
    CHECK(inlinePort->port == 40000);
    const std::optional<NetClientOptions> flag = parse({"--port", "40001", "10.0.0.2"}, error);
    REQUIRE(flag.has_value());
    CHECK(flag->address == "10.0.0.2");
    CHECK(flag->port == 40001);
}

TEST_CASE("every flag sets its field")
{
    std::string error;
    const std::optional<NetClientOptions> o =
        parse({"127.0.0.1:40000", "--name", "WINE", "--password", "secret", "--bot-skill", "easy", "--ready-when", "2",
               "--seconds", "90", "--report", "wine.json"},
              error);
    REQUIRE_MESSAGE(o.has_value(), error);
    CHECK(o->name == "WINE");
    CHECK(o->password == "secret");
    CHECK(o->botLevel == sim::BotLevel::Easy);
    CHECK(o->readyWhen == 2);
    CHECK(o->seconds == 90);
    CHECK(o->reportPath == "wine.json");
}

TEST_CASE("--host takes no address; --bind, --port and --match-seconds set its room")
{
    std::string error;
    const std::optional<NetClientOptions> defaults = parse({"--host"}, error);
    REQUIRE_MESSAGE(defaults.has_value(), error);
    CHECK(defaults->host);
    CHECK(defaults->address.empty());
    CHECK(defaults->bind == "0.0.0.0");
    CHECK(defaults->port == kGamePort);
    CHECK(defaults->matchSeconds == 180);
    const std::optional<NetClientOptions> o =
        parse({"--host", "--bind", "127.0.0.1", "--port", "0", "--match-seconds", "20"}, error);
    REQUIRE_MESSAGE(o.has_value(), error);
    CHECK(o->bind == "127.0.0.1");
    CHECK(o->port == 0);
    CHECK(o->matchSeconds == 20);
}

TEST_CASE("a bad flag or value is refused, with a message")
{
    const std::vector<std::vector<std::string_view>> bad{
        {},                                   // no server, and no --host
        {"--bogus", "127.0.0.1"},             // an unknown option
        {"127.0.0.1", "127.0.0.2"},           // two servers
        {"--host", "127.0.0.1"},              // a host joins itself
        {"127.0.0.1", "--bind", "127.0.0.1"}, // --bind is the host's
        {"127.0.0.1", "--match-seconds", "20"},
        {"127.0.0.1:"},
        {":40000"},
        {"127.0.0.1:x"},
        {"127.0.0.1:0"},
        {"127.0.0.1:65536"},
        {"127.0.0.1:40000", "--port", "40001"}, // the port twice
        {"127.0.0.1", "--port", "0"},           // only a host listens on any free port
        {"127.0.0.1", "--port"},
        {"127.0.0.1", "--ready-when", "0"},
        {"127.0.0.1", "--ready-when", "9"},
        {"127.0.0.1", "--seconds", "0"},
        {"127.0.0.1", "--seconds", "86401"},
        {"127.0.0.1", "--bot-skill", "expert"},
        {"127.0.0.1", "--name", ""},
        {"127.0.0.1", "--name", "12345678901234567"},                     // 17 bytes
        {"127.0.0.1", "--password", "123456789012345678901234567890123"}, // 33 bytes
        {"--host", "--match-seconds", "9"},
        {"--host", "--match-seconds", "601"},
        {"127.0.0.1", "--report", ""},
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

TEST_CASE("runNetClientMain: --help gives 0, a usage error 2")
{
    const sim::BotFactory none;
    CHECK(runNetClientMain(std::vector<std::string_view>{"--help"}, none) == 0);
    CHECK(runNetClientMain(std::vector<std::string_view>{"--ready-when", "0", "127.0.0.1"}, none) == 2);
}

TEST_CASE("the report: ok only for a completed, synced match with no resync; D13's keys in order")
{
    NetClientReport r;
    r.synced = true;
    r.matchOver = true;
    CHECK(r.ok());
    r.resyncs = 1;
    CHECK_FALSE(r.ok());
    r.resyncs = 0;
    r.matchOver = false;
    CHECK_FALSE(r.ok());
    r.matchOver = true;
    r.synced = false;
    CHECK_FALSE(r.ok());

    r.synced = true;
    r.corrections = 3;
    r.falseWrecks = 1;
    r.eventsDigest = 0xabu;
    r.standingsDigest = 0xcdu;
    r.srttMs = 12.5;
    const std::string client = "{\n"
                               "  \"synced\": true,\n"
                               "  \"match_over\": true,\n"
                               "  \"resyncs\": 0,\n"
                               "  \"corrections\": 3,\n"
                               "  \"false_wrecks\": 1,\n"
                               "  \"events_digest\": \"00000000000000ab\",\n"
                               "  \"standings_digest\": \"00000000000000cd\",\n"
                               "  \"srtt_ms\": 12.5";
    CHECK(r.toJson() == client + "\n}\n");
    RoomReport room;
    room.matches = 1;
    room.eventsDigest = 0xabu;
    room.standingsDigest = 0xcdu;
    room.ownerThreadViolations = 2;
    r.room = room;
    CHECK(r.toJson() == client + ",\n"
                                 "  \"room_matches\": 1,\n"
                                 "  \"room_events_digest\": \"00000000000000ab\",\n"
                                 "  \"room_standings_digest\": \"00000000000000cd\",\n"
                                 "  \"room_owner_thread_violations\": 2\n"
                                 "}\n");
}
} // TEST_SUITE("net/net-client")
