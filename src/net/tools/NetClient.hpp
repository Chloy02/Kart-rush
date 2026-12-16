// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// kartrush --net-client: the headless bot client (M5 D13). It joins a room with a LobbyClient, readies once enough
// humans are in the lobby (--ready-when), and plays one match on a PredictedClient whose input is a bot made by the
// BotFactory it is given (main.cpp passes bots::botFactory(): P10). With --host it first runs a HostedRoom in-process
// and joins it over its loopback: the game's host path without rendering. It ends at the match's ReturnToLobby, or
// after --seconds, and prints its report as JSON. scripts/test-online.sh compares the reports' digests with the
// server's (D18).
#pragma once

#include "net/lobby/Discovery.hpp"
#include "net/lobby/Room.hpp"
#include "sim/tools/BotHook.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace kr::net {

struct NetClientOptions {
    std::string address;          // the server's: "a.b.c.d", "localhost" or a name; empty with host
    uint16_t port = kGamePort;    // the server's; with host, the one to listen on (0: any free one)
    bool host = false;            // run a HostedRoom here and join it over its loopback
    std::string bind = "0.0.0.0"; // with host: the address the room listens on
    uint16_t matchSeconds = 180;  // with host: the room's match length
    std::string name = "BOT", password;
    sim::BotLevel botLevel = sim::BotLevel::Normal; // this client's own bot
    uint8_t readyWhen = 1;                          // ready once this many humans are in the lobby
    double seconds = 600;                           // give up after this long, in wall time
    std::string reportPath;                         // empty: stdout only
};

// A bad flag or value gives nullopt and a message in `error`. --help is runNetClientMain's.
[[nodiscard]] std::optional<NetClientOptions> parseNetClientOptions(std::span<const std::string_view> args,
                                                                    std::string& error);

struct NetClientReport {
    bool synced = false, matchOver = false; // matchOver: the match's ReturnToLobby came
    uint32_t resyncs = 0, corrections = 0;
    uint32_t falseWrecks = 0; // shown, then cancelled (D14)
    // Of the KartWrecked and LootPicked events the client's ledger confirmed, and of its last confirmed match block:
    // equal to the server's when the client saw the server's match (MatchDigest.hpp).
    uint64_t eventsDigest = 0, standingsDigest = 0;
    double srttMs = 0;
    std::optional<RoomReport> room; // with host: the hosted room's, after it stopped

    // The match completed, synced, with no resync: the exit status 0.
    [[nodiscard]] bool ok() const { return synced && matchOver && resyncs == 0; }
    // synced, match_over, resyncs, corrections, false_wrecks, events_digest, standings_digest, srtt_ms; with a room,
    // then room_matches, room_events_digest and room_standings_digest. One key per line; digests as 16 hex digits.
    [[nodiscard]] std::string toJson() const;
};

// Plays one match. Errors (an address that does not resolve, a host that cannot bind) are logged and give a report
// that is not ok().
[[nodiscard]] NetClientReport runNetClient(const NetClientOptions& o, const sim::BotFactory& bots);

// The command: prints the report's JSON to stdout, and to --report FILE. 0 when ok(), 1 when not, 2 for a usage error.
// --help prints the usage and gives 0.
[[nodiscard]] int runNetClientMain(std::span<const std::string_view> args, const sim::BotFactory& bots);

} // namespace kr::net
