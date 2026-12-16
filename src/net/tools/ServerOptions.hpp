// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// kartrush-server's command line and its whole program (M5 D12, ADR-005's dedicated server; review B1: here, in
// kr_net, so that kr_tests links it; src/server/main.cpp only calls runServer). The server is one RoomThread on an
// EnetTransport, with LAN discovery only when --lan asks for it. It runs until SIGINT or SIGTERM, or with --once until
// its first match is back in the lobby, then writes its report.
#pragma once

#include "net/lobby/Discovery.hpp"
#include "net/lobby/Room.hpp"
#include "net/transport/UdpSocket.hpp"
#include "sim/tools/BotHook.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace kr::net {

struct ServerOptions {
    NetAddress bind = anyAddress(kGamePort);
    RoomConfig room; // dedicated; its gamePort and bots are runServer's to set
    bool lan = false;
    uint16_t discoveryPort = kDiscoveryPort;
    std::string reportPath; // empty: no report file
};

// A bad flag or value gives nullopt and a message in `error`. --help is runServer's, not an option.
[[nodiscard]] std::optional<ServerOptions> parseServerOptions(std::span<const std::string_view> args,
                                                              std::string& error);

// kartrush-server's whole program after the CPU check: 0 a clean stop (SIGINT, SIGTERM, or --once done), 2 a usage
// error, 3 the port could not be bound, 4 the room stopped on an error (review M8), 1 the report could not be written.
// --help and --version print and give 0.
[[nodiscard]] int runServer(std::span<const std::string_view> args, const sim::BotFactory& bots);

// Where --lan's discovery socket binds (review M3): `port` on the bound address when that is loopback, and on 0.0.0.0
// otherwise, because Linux delivers a 255.255.255.255 broadcast only to a socket bound to INADDR_ANY.
[[nodiscard]] NetAddress lanDiscoveryAddress(NetAddress bind, uint16_t port);

// The --report JSON: matches, humans, bots (of the last match), events_digest and standings_digest (16 hex digits, so
// that no JSON reader rounds them), one key per line.
[[nodiscard]] std::string serverReportJson(const RoomReport& report);

// The tools' shared number rule (kartrush-server, kartrush --net-client): a whole number in [lo, hi], all of the
// text, no sign; nullopt otherwise.
[[nodiscard]] std::optional<uint64_t> parseCount(std::string_view text, uint64_t lo, uint64_t hi);
// A digest as the reports write it: 16 lowercase hex digits.
[[nodiscard]] std::string digestText(uint64_t digest);
// Writes `text` to `path`, replacing it; false when any step fails.
[[nodiscard]] bool writeTextFile(const std::string& path, std::string_view text);

} // namespace kr::net
