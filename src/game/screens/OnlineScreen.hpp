// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The online screens (M5 D21): connecting, the LAN list, the lobby, the match and a closed message. An OnlineChoice
// (Screens.hpp) opens one, from --host or --join or from the title's Host and Join (M6 D24), as its name and look:
//   host          a HostedRoom on --bind:--port (its room thread is net's, so the game starts no thread: P3), with LAN
//                 discovery on UDP 47830, or on 127.0.0.1:0 for a loopback bind (B3), joined over its loopback;
//   join ADDR     ENet to ADDR; join without one lists the LAN's rooms (arrows and Enter).
// In the lobby R toggles ready and the host cycles the settings with 1 to 5 (D7). At StartMatch a PracticeScreen plays
// the match on the lobby's match transport (an online LocalMatch), and it goes when the room sends everyone back to the
// lobby. Closed: the reason, and Enter or Q quits. Q quits from every phase, or goes back to the title in a run that
// began there (quitsToTitle). With --autodrive it readies by itself 2 s into each lobby visit (the host smoke). Main
// thread only (P3).
#pragma once

#include "game/app/Screen.hpp"
#include "game/save/Cosmetics.hpp"
#include "game/screens/Screens.hpp"
#include "net/Clock.hpp"
#include "net/lobby/Discovery.hpp"
#include "net/model/Wire.hpp"
#include "net/transport/UdpSocket.hpp"
#include "sim/SimTypes.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace kr::net {
class EnetTransport;
class HostedRoom;
class LobbyClient;
class Transport;
} // namespace kr::net

namespace kr::game {

class App;
class PracticeScreen;

// D7: the host's key 1 to 5 cycles the arena (in ArenaIds' order), the match's length (120, 180, 300 s), bots on and
// off, their level and the most players (1 to 8). Any other key changes nothing.
[[nodiscard]] net::LobbySettings cycleSetting(net::LobbySettings s, int key);

// M6 D17: each match seat's kart look from the roster (slot i is seat i): a member's as its Join sent it, clamped to
// the catalogue, since it is untrusted; a bot's and an empty slot's the default.
[[nodiscard]] std::array<KartLook, sim::kMaxKarts> rosterLooks(const net::LobbyState& lobby);

class OnlineScreen final : public Screen {
  public:
    // Hosts, connects or starts the LAN search, as `choice` says; App's options give the rest (makeOnlineScreen).
    OnlineScreen(App& app, OnlineChoice choice);
    ~OnlineScreen() override;
    OnlineScreen(const OnlineScreen&) = delete;
    OnlineScreen& operator=(const OnlineScreen&) = delete;

    [[nodiscard]] const char* name() const override { return "online"; }
    void update(float dtSeconds) override;
    void draw() override;
    // phase ("browse", "connecting", "lobby", "match" or "closed"), humans (in the lobby's roster) and in_match; in a
    // match, the match's own fields (PracticeScreen::telemetry) after them.
    [[nodiscard]] std::string telemetry() const override;
    // client_owner_thread_violations, over every match played, and matches. The room's server runs on the room thread,
    // which reports no count to the game.
    [[nodiscard]] std::string finish() override;
    [[nodiscard]] bool ready() const override; // in a match, and its client synced

  private:
    [[nodiscard]] const net::Clock& clock() const;
    [[nodiscard]] const char* phase() const;
    [[nodiscard]] bool closed() const;    // could not host, find or connect, or the lobby client closed
    void connect(net::NetAddress server); // ENet to the server, then the lobby client
    void joinLobby(net::Transport& transport);
    void endMatch(); // the match goes, its client's owner-thread count kept
    void browse();
    void updateLobby(float dtSeconds);
    [[nodiscard]] std::vector<std::string> lines() const; // what draw() shows outside a match

    // Teardown runs upwards: the match before the lobby client it was built on, that before its transport, and the
    // HostedRoom (whose loopback the host's clients use) last.
    App& app_;
    OnlineChoice choice_;
    net::SteadyClock ownClock_; // --join's; the host's clients run on the HostedRoom's
    std::unique_ptr<net::HostedRoom> hosted_;
    std::unique_ptr<net::DiscoveryBrowser> browser_;
    std::vector<net::DiscoveredServer> servers_;
    std::size_t selected_ = 0;
    std::unique_ptr<net::EnetTransport> enet_;
    std::unique_ptr<net::LobbyClient> lobby_;
    std::unique_ptr<PracticeScreen> match_;
    std::string failure_;       // why it could not host, find or connect; the lobby's closedReason() otherwise
    float lobbySeconds_ = 0.0f; // in the lobby since it was reached, or since the last match
    int matches_ = 0;
    uint64_t clientViolations_ = 0; // of the matches gone
};

} // namespace kr::game
