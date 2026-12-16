// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/tools/NetClient.hpp"

#include "core/Log.hpp"
#include "net/Clock.hpp"
#include "net/client/EventLedger.hpp"
#include "net/client/PredictedClient.hpp"
#include "net/lobby/LobbyClient.hpp"
#include "net/model/ArenaIds.hpp"
#include "net/model/OnlineRules.hpp"
#include "net/model/Wire.hpp"
#include "net/tools/MatchAudit.hpp"
#include "net/tools/MatchDigest.hpp"
#include "net/tools/ServerOptions.hpp"
#include "net/transport/EnetTransport.hpp"
#include "net/transport/UdpSocket.hpp"
#include "sim/Events.hpp"
#include "sim/WorldState.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <memory>
#include <set>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace kr::net {

namespace {

constexpr std::string_view kUsage =
    "Usage: kartrush --net-client ADDRESS[:PORT] [OPTIONS]\n"
    "       kartrush --net-client --host [--bind ADDR] [--port N] [--match-seconds N] [OPTIONS]\n"
    "\n"
    "A headless bot client: it joins the room at ADDRESS (with --host, it hosts one here and joins that), plays one\n"
    "match with a bot driving, and prints its report as JSON. Exits 0 when the match completed, synced, with no\n"
    "resync, 1 when not, and 2 for a usage error.\n"
    "\n"
    "  --port N           the server's UDP port (47831); with --host, the one to listen on (0: any free one)\n"
    "  --host             host a room here, as the game's --host does, and join it\n"
    "  --bind ADDR        with --host: the address to listen on (0.0.0.0: every interface)\n"
    "  --match-seconds N  with --host: the match length, 10 to 600 (180)\n"
    "  --name NAME        the player's name, 1 to 16 bytes (BOT)\n"
    "  --password P       the room's password, at most 32 bytes\n"
    "  --bot-skill L      the bot's level: easy, normal or hard (normal)\n"
    "  --ready-when N     ready once N humans are in the lobby, 1 to 8 (1)\n"
    "  --seconds N        give up after N seconds, 1 to 86400 (600)\n"
    "  --report FILE      write the report there too\n";

constexpr std::array<std::string_view, 9> kValued{"--port",       "--bind",     "--match-seconds",
                                                  "--name",       "--password", "--bot-skill",
                                                  "--ready-when", "--seconds",  "--report"};

// As RoomThread's: 1 ms keeps each tick within about a millisecond of its due time.
constexpr auto kPumpInterval = std::chrono::milliseconds(1);
// --host: the room keeps serving this long after the match, so that ENet can resend a lost ReturnToLobby.
constexpr auto kHostGrace = std::chrono::seconds(2);

[[nodiscard]] std::size_t humans(const LobbyState& lobby)
{
    return static_cast<std::size_t>(std::count_if(lobby.slots.begin(), lobby.slots.end(),
                                                  [](const LobbySlot& s) { return s.kind == LobbySlot::Kind::Human; }));
}

} // namespace

std::optional<NetClientOptions> parseNetClientOptions(std::span<const std::string_view> args, std::string& error)
{
    NetClientOptions o;
    std::optional<std::string_view> server; // ADDRESS[:PORT]
    bool portGiven = false, hostOnly = false;
    const auto fail = [&error](std::string message) -> std::optional<NetClientOptions> {
        error = std::move(message);
        return std::nullopt;
    };
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view name = args[i];
        if (name == "--host") {
            o.host = true;
            continue;
        }
        if (!name.starts_with("--")) {
            if (server) {
                return fail("one server only, not '" + std::string(name) + "' too");
            }
            server = name;
            continue;
        }
        if (std::find(kValued.begin(), kValued.end(), name) == kValued.end()) {
            return fail("unknown option '" + std::string(name) + "'");
        }
        if (++i >= args.size()) {
            return fail(std::string(name) + " needs a value");
        }
        const std::string_view value = args[i];
        const std::string bad = std::string(name) + ": '" + std::string(value) + "' ";
        std::optional<uint64_t> n;
        if (name == "--port") {
            if (!(n = parseCount(value, 0, 65'535))) {
                return fail(bad + "is not a port, 0 to 65535");
            }
            o.port = static_cast<uint16_t>(*n);
            portGiven = true;
        } else if (name == "--bind") {
            o.bind = value;
            hostOnly = true;
        } else if (name == "--match-seconds") {
            if (!(n = parseCount(value, 10, 600))) {
                return fail(bad + "is not 10 to 600");
            }
            o.matchSeconds = static_cast<uint16_t>(*n);
            hostOnly = true;
        } else if (name == "--name") {
            if (value.empty() || value.size() > kNameBytes) {
                return fail(bad + "is not 1 to 16 bytes");
            }
            o.name = value;
        } else if (name == "--password") {
            if (value.size() > kPasswordBytes) {
                return fail("--password is more than 32 bytes"); // the password itself is never echoed
            }
            o.password = value;
        } else if (name == "--bot-skill") {
            const std::optional<sim::BotLevel> level = sim::parseBotLevel(value);
            if (!level) {
                return fail(bad + "is not easy, normal or hard");
            }
            o.botLevel = *level;
        } else if (name == "--ready-when") {
            if (!(n = parseCount(value, 1, sim::kMaxKarts))) {
                return fail(bad + "is not 1 to 8");
            }
            o.readyWhen = static_cast<uint8_t>(*n);
        } else if (name == "--seconds") {
            if (!(n = parseCount(value, 1, 86'400))) {
                return fail(bad + "is not 1 to 86400");
            }
            o.seconds = static_cast<double>(*n);
        } else { // --report
            if (value.empty()) {
                return fail("--report needs a file name");
            }
            o.reportPath = value;
        }
    }
    if (o.host) {
        return server ? fail("--host joins its own room: give no ADDRESS") : std::optional(o);
    }
    if (!server) {
        return fail("give the server's ADDRESS[:PORT], or --host");
    }
    if (hostOnly) {
        return fail("--bind and --match-seconds are --host's");
    }
    const std::size_t colon = server->rfind(':');
    o.address = server->substr(0, colon);
    if (o.address.empty()) {
        return fail("'" + std::string(*server) + "' has no address");
    }
    if (colon != std::string_view::npos) {
        const std::optional<uint64_t> port = parseCount(server->substr(colon + 1), 1, 65'535);
        if (portGiven || !port) {
            return fail("'" + std::string(*server) + "': give one port, 1 to 65535");
        }
        o.port = static_cast<uint16_t>(*port);
    } else if (o.port == 0) {
        return fail("--port 0 (any free port) is only for --host");
    }
    return o;
}

std::string NetClientReport::toJson() const
{
    std::array<char, 32> srtt{};
    std::snprintf(srtt.data(), srtt.size(), "%.1f", srttMs);
    std::string json = std::string("{\n  \"synced\": ") + (synced ? "true" : "false") +
                       ",\n  \"match_over\": " + (matchOver ? "true" : "false") +
                       ",\n  \"resyncs\": " + std::to_string(resyncs) +
                       ",\n  \"corrections\": " + std::to_string(corrections) +
                       ",\n  \"false_wrecks\": " + std::to_string(falseWrecks) + ",\n  \"events_digest\": \"" +
                       digestText(eventsDigest) + "\",\n  \"standings_digest\": \"" + digestText(standingsDigest) +
                       "\",\n  \"srtt_ms\": " + srtt.data();
    if (room) {
        json += ",\n  \"room_matches\": " + std::to_string(room->matches) + ",\n  \"room_events_digest\": \"" +
                digestText(room->eventsDigest) + "\",\n  \"room_standings_digest\": \"" +
                digestText(room->standingsDigest) +
                "\",\n  \"room_owner_thread_violations\": " + std::to_string(room->ownerThreadViolations);
    }
    return json + "\n}\n";
}

NetClientReport runNetClient(const NetClientOptions& o, const sim::BotFactory& bots)
{
    NetClientReport report;
    SteadyClock clock;
    // Declared first, so destroyed last: whatever is built on its loopback must go before it (Room.hpp).
    std::unique_ptr<HostedRoom> hosted;
    std::unique_ptr<EnetTransport> enet;
    Transport* transport = nullptr;
    if (o.host) {
        const std::optional<NetAddress> bind = resolveAddress(o.bind, o.port);
        if (!bind) {
            KR_LOG_ERROR("--net-client: '%s' is not an address to host on", o.bind.c_str());
            return report;
        }
        HostConfig cfg;
        cfg.bind = *bind;
        cfg.discovery = anyAddress(kDiscoveryPort); // the game's host's: B3 makes it 127.0.0.1:0 on a loopback bind
        cfg.room.settings.matchSeconds = o.matchSeconds;
        cfg.room.once = true; // one match, as this client plays
        cfg.room.bots = bots;
        try {
            hosted = std::make_unique<HostedRoom>(std::move(cfg));
        } catch (const std::runtime_error& e) {
            KR_LOG_ERROR("--net-client: %s", e.what());
            return report;
        }
        KR_LOG_INFO("--net-client: hosting on %s", NetAddress{bind->hostBe, hosted->port()}.toString().c_str());
        transport = &hosted->hostClientTransport();
    } else {
        const std::optional<NetAddress> server = resolveAddress(o.address, o.port);
        enet = server ? EnetTransport::connect(*server) : nullptr;
        if (!enet) {
            KR_LOG_ERROR("--net-client: cannot reach '%s' on port %u", o.address.c_str(),
                         static_cast<unsigned>(o.port));
            return report;
        }
        transport = enet.get();
    }

    LobbyClient lobby(*transport, LobbyClientConfig{o.name, o.password}, clock);
    std::unique_ptr<PredictedClient> client;
    std::set<sim::SimEvent> confirmed; // distinct: a key forgotten and confirmed again counts once
    WreckTally wrecks;
    bool ready = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(o.seconds);
    while (std::chrono::steady_clock::now() < deadline) {
        lobby.pump();
        if (lobby.state() == LobbyClient::State::Closed) {
            const std::string_view why = lobby.closedReason();
            KR_LOG_ERROR("--net-client: %.*s", static_cast<int>(why.size()), why.data());
            break;
        }
        if (client && lobby.state() == LobbyClient::State::Lobby) {
            report.matchOver = true; // the match's ReturnToLobby
            break;
        }
        if (const std::optional<StartMatch> start = lobby.takeStart()) {
            ClientConfig cfg;
            cfg.arena = arenaForId(start->arenaId).value(); // StartMatch decodes only with an id in the table
            cfg.rules = onlineRules(*start);                // I1: the server's rules
            cfg.arenaId = start->arenaId;
            // D13: a bot with every seat in its mask; the lobby slot is the match seat (D4), so it is made now, before
            // the first tick. Its graph was built before this client readied.
            sim::SeatDriver driver = [](const sim::WorldState&, uint8_t, sim::Tick) { return sim::InputCmd{}; };
            if (bots) {
                driver = bots({.arena = &cfg.arena,
                               .rules = cfg.rules,
                               .matchSeed = start->matchSeed,
                               .seat = start->seat,
                               .botMask = 0xFF,
                               .level = o.botLevel});
            }
            client = std::make_unique<PredictedClient>(cfg, lobby.matchTransport(), clock, std::move(driver));
        }
        if (client) {
            client->pump();
            const std::span<const LedgerAction> actions = client->ledger().actions();
            tallyWrecks(actions, wrecks);
            for (const LedgerAction& action : actions) {
                if (action.kind == LedgerActionKind::Confirm) {
                    confirmed.insert(action.event);
                }
            }
        }
        if (!ready && lobby.state() == LobbyClient::State::Lobby && lobby.lobby() &&
            humans(*lobby.lobby()) >= o.readyWhen) {
            if (bots) {
                // The arena's graph, built here in the lobby: at StartMatch it would hold up this client's Hello.
                const sim::ArenaDef arena = arenaForId(lobby.lobby()->settings.arenaId).value();
                static_cast<void>(bots({.arena = &arena, .botMask = 0xFF, .level = o.botLevel}));
            }
            lobby.setReady(true);
            ready = true;
        }
        std::this_thread::sleep_for(kPumpInterval);
    }

    if (client) {
        const ClientStats& stats = client->stats();
        report.synced = client->synced();
        report.resyncs = stats.resyncs;
        report.corrections = stats.corrections;
        report.falseWrecks = wrecks.cancelled;
        report.eventsDigest = eventsDigest(std::vector<sim::SimEvent>(confirmed.begin(), confirmed.end()));
        report.standingsDigest = standingsDigest(client->confirmedMatch());
        report.srttMs = static_cast<double>(stats.srttUs) / 1000.0;
        client.reset();
    }
    if (hosted) {
        std::this_thread::sleep_for(kHostGrace);
        hosted->stop();
        report.room = hosted->report();
    }
    return report;
}

int runNetClientMain(std::span<const std::string_view> args, const sim::BotFactory& bots)
{
    for (const std::string_view arg : args) {
        if (arg == "--help" || arg == "-h") {
            std::fwrite(kUsage.data(), 1, kUsage.size(), stdout);
            return 0;
        }
    }
    std::string error;
    const std::optional<NetClientOptions> o = parseNetClientOptions(args, error);
    if (!o) {
        KR_LOG_ERROR("--net-client: %s (see --net-client --help)", error.c_str());
        return 2;
    }
    const NetClientReport report = runNetClient(*o, bots);
    const std::string json = report.toJson();
    std::fwrite(json.data(), 1, json.size(), stdout);
    std::fflush(stdout);
    if (!o->reportPath.empty() && !writeTextFile(o->reportPath, json)) {
        KR_LOG_ERROR("--net-client: cannot write the report to %s", o->reportPath.c_str());
        return 1;
    }
    return report.ok() ? 0 : 1;
}

} // namespace kr::net
