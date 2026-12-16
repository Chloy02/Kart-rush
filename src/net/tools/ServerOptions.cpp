// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/tools/ServerOptions.hpp"

#include "core/Log.hpp"
#include "core/Version.hpp"
#include "net/Clock.hpp"
#include "net/model/ArenaIds.hpp"
#include "net/model/Wire.hpp"
#include "net/transport/EnetTransport.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdio>
#include <limits>
#include <memory>
#include <system_error>
#include <thread>
#include <utility>

namespace kr::net {

namespace {

constexpr std::string_view kUsage =
    "Usage: kartrush-server [OPTIONS]\n"
    "\n"
    "Runs a room with no host: players join, ready up and play, and bots fill the empty seats. It runs until SIGINT\n"
    "(Ctrl+C) or SIGTERM. Exits 0 after a clean stop, 2 for a usage error, 3 when the port cannot be bound and 4\n"
    "when the room stops on an error.\n"
    "\n"
    "  --port N            the game's UDP port (47831)\n"
    "  --bind ADDR         the address to listen on (0.0.0.0: every interface)\n"
    "  --arenas a,b        the arenas, one per match in turn (proving-grounds)\n"
    "  --max-players N     the most humans, 1 to 8 (8)\n"
    "  --bots fill|N|off   bots in the empty seats (fill); 0 is off, and 1 to 8 fill too, for now\n"
    "  --bot-skill L       the bots' level: easy, normal or hard (normal)\n"
    "  --password P        the password to join, at most 32 bytes; it crosses the network unencrypted\n"
    "  --match-seconds N   10 to 600 (180)\n"
    "  --countdown N       seconds from the first ready to the start, 0 to 600 (10)\n"
    "  --name NAME         the server's name in the lobby and the LAN list: 1 to 24 printable ASCII bytes (Kart Rush)\n"
    "  --lan               answer LAN discovery (off by default)\n"
    "  --discovery-port N  the LAN discovery port (47830)\n"
    "  --seed N            the first match's seed; each later match's is one more (1)\n"
    "  --once              stop once the first match is back in the lobby\n"
    "  --report FILE       write the report there, as JSON, when the server stops\n"
    "  --version           print the version and exit\n"
    "  --help              print this help and exit\n";

// The options that take a value; --lan and --once take none.
constexpr std::array<std::string_view, 13> kValued{
    "--port",          "--bind",      "--arenas", "--max-players",    "--bots", "--bot-skill", "--password",
    "--match-seconds", "--countdown", "--name",   "--discovery-port", "--seed", "--report"};

// --once: the room keeps serving this long after its last ReturnToLobby, so that ENet can resend one that was lost.
constexpr auto kOnceGrace = std::chrono::seconds(2);
constexpr auto kWaitStep = std::chrono::milliseconds(50);

volatile std::sig_atomic_t gStopRequested = 0;

extern "C" void onStopSignal(int /*signal*/)
{
    gStopRequested = 1;
}

[[nodiscard]] bool printable(std::string_view text)
{
    return std::all_of(text.begin(), text.end(), [](char c) { return c >= 0x20 && c <= 0x7E; });
}

} // namespace

std::optional<uint64_t> parseCount(std::string_view text, uint64_t lo, uint64_t hi)
{
    uint64_t n = 0;
    const char* const last = text.data() + text.size();
    const auto [end, ec] = std::from_chars(text.data(), last, n);
    if (ec != std::errc{} || end != last || n < lo || n > hi) {
        return std::nullopt;
    }
    return n;
}

std::string digestText(uint64_t digest)
{
    std::array<char, 17> text{};
    std::snprintf(text.data(), text.size(), "%016llx", static_cast<unsigned long long>(digest));
    return text.data();
}

bool writeTextFile(const std::string& path, std::string_view text)
{
    std::FILE* const file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) {
        return false;
    }
    const bool written = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    return std::fclose(file) == 0 && written;
}

std::optional<ServerOptions> parseServerOptions(std::span<const std::string_view> args, std::string& error)
{
    ServerOptions o;
    std::optional<std::string_view> bindText;
    uint16_t port = kGamePort;
    const auto fail = [&error](std::string message) -> std::optional<ServerOptions> {
        error = std::move(message);
        return std::nullopt;
    };
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view name = args[i];
        if (name == "--lan" || name == "--once") {
            (name == "--lan" ? o.lan : o.room.once) = true;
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
        if (name == "--port" || name == "--discovery-port") {
            if (!(n = parseCount(value, 1, 65'535))) {
                return fail(bad + "is not a port, 1 to 65535");
            }
            (name == "--port" ? port : o.discoveryPort) = static_cast<uint16_t>(*n);
        } else if (name == "--bind") {
            bindText = value;
        } else if (name == "--arenas") {
            o.room.arenaRotation.clear();
            for (std::size_t start = 0;;) {
                const std::size_t comma = value.find(',', start);
                const std::optional<uint8_t> id = arenaIdForName(value.substr(start, comma - start));
                if (!id) {
                    return fail(bad + "names an arena that does not exist");
                }
                o.room.arenaRotation.push_back(*id);
                if (comma == std::string_view::npos) {
                    break;
                }
                start = comma + 1;
            }
        } else if (name == "--max-players") {
            if (!(n = parseCount(value, 1, sim::kMaxKarts))) {
                return fail(bad + "is not 1 to 8");
            }
            o.room.settings.maxPlayers = static_cast<uint8_t>(*n);
        } else if (name == "--bots") {
            // shortcut: the room fills every empty seat or none (RoomConfig has no bot count), so 1-8 mean fill; a
            // real count needs a Room field, after M5.
            if (value == "fill" || value == "off") {
                o.room.settings.bots = value == "fill";
            } else if ((n = parseCount(value, 0, sim::kMaxKarts))) {
                o.room.settings.bots = *n > 0;
            } else {
                return fail(bad + "is not fill, off or 0 to 8");
            }
        } else if (name == "--bot-skill") {
            const std::optional<sim::BotLevel> level = sim::parseBotLevel(value);
            if (!level) {
                return fail(bad + "is not easy, normal or hard");
            }
            o.room.settings.botLevel = *level;
        } else if (name == "--password") {
            if (value.size() > kPasswordBytes) {
                return fail("--password is more than 32 bytes"); // the password itself is never echoed
            }
            o.room.password = value;
        } else if (name == "--match-seconds") {
            if (!(n = parseCount(value, 10, 600))) {
                return fail(bad + "is not 10 to 600");
            }
            o.room.settings.matchSeconds = static_cast<uint16_t>(*n);
        } else if (name == "--countdown") {
            if (!(n = parseCount(value, 0, 600))) {
                return fail(bad + "is not 0 to 600");
            }
            o.room.countdownSeconds = static_cast<uint32_t>(*n);
        } else if (name == "--name") {
            if (value.empty() || value.size() > kServerNameBytes || !printable(value)) {
                return fail(bad + "is not 1 to 24 printable ASCII bytes");
            }
            o.room.serverName = {};
            std::copy(value.begin(), value.end(), o.room.serverName.begin());
        } else if (name == "--seed") {
            if (!(n = parseCount(value, 0, std::numeric_limits<uint64_t>::max()))) {
                return fail(bad + "is not a whole number");
            }
            o.room.firstSeed = *n;
        } else { // --report
            if (value.empty()) {
                return fail("--report needs a file name");
            }
            o.reportPath = value;
        }
    }
    if (!bindText) {
        o.bind = anyAddress(port);
    } else if (const std::optional<NetAddress> bind = resolveAddress(*bindText, port)) {
        o.bind = *bind;
    } else {
        return fail("--bind: '" + std::string(*bindText) + "' is not an address");
    }
    return o;
}

std::string serverReportJson(const RoomReport& r)
{
    return "{\n  \"matches\": " + std::to_string(r.matches) + ",\n  \"humans\": " + std::to_string(r.humans) +
           ",\n  \"bots\": " + std::to_string(r.bots) + ",\n  \"events_digest\": \"" + digestText(r.eventsDigest) +
           "\",\n  \"standings_digest\": \"" + digestText(r.standingsDigest) + "\"\n}\n";
}

int runServer(std::span<const std::string_view> args, const sim::BotFactory& bots)
{
    for (const std::string_view arg : args) {
        if (arg == "--help" || arg == "-h") {
            std::fwrite(kUsage.data(), 1, kUsage.size(), stdout);
            return 0;
        }
        if (arg == "--version") {
            std::printf("%s\n", core::versionLine().c_str());
            return 0;
        }
    }
    std::string error;
    std::optional<ServerOptions> o = parseServerOptions(args, error);
    if (!o) {
        KR_LOG_ERROR("kartrush-server: %s (see --help)", error.c_str());
        return 2;
    }
    EnetLimits limits;
    limits.peers = std::size_t{o->room.settings.maxPlayers} + 2; // D2: room to tell a joiner beyond them LobbyFull
    const std::unique_ptr<EnetTransport> enet = EnetTransport::listen(o->bind, limits);
    if (!enet) {
        KR_LOG_ERROR("kartrush-server: cannot listen on %s", o->bind.toString().c_str());
        return 3;
    }
    const NetAddress listening{o->bind.hostBe, enet->localPort()};
    std::optional<NetAddress> discovery;
    if (o->lan) {
        discovery = lanDiscoveryAddress(o->bind, o->discoveryPort); // ADR-005: off unless asked for
    }
    const bool once = o->room.once;
    o->room.dedicated = true;
    o->room.gamePort = listening.port; // what discovery replies carry
    o->room.bots = bots;
    SteadyClock clock;
    RoomThread room(std::move(o->room), *enet, clock, discovery);
    std::signal(SIGINT, onStopSignal);
    std::signal(SIGTERM, onStopSignal);
    room.start();
    KR_LOG_INFO("kartrush-server: listening on %s%s", listening.toString().c_str(),
                discovery ? ", with LAN discovery" : "");
    // closed(): with --once after the first match, or when the room failed (M8).
    while (gStopRequested == 0 && !room.closed()) {
        std::this_thread::sleep_for(kWaitStep);
    }
    if (gStopRequested == 0 && once) {
        std::this_thread::sleep_for(kOnceGrace);
    }
    room.stop();
    const RoomReport report = room.report();
    KR_LOG_INFO("kartrush-server: stopped after %u matches", static_cast<unsigned>(report.matches));
    if (!o->reportPath.empty() && !writeTextFile(o->reportPath, serverReportJson(report))) {
        KR_LOG_ERROR("kartrush-server: cannot write the report to %s", o->reportPath.c_str());
        return 1;
    }
    return report.failed ? 4 : 0;
}

NetAddress lanDiscoveryAddress(NetAddress bind, uint16_t port)
{
    return bind.loopback() ? NetAddress{bind.hostBe, port} : anyAddress(port);
}

} // namespace kr::net
