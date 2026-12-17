// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The online screens (M5 D21): connecting, the LAN list, the lobby, the match and a closed message. An OnlineChoice
// (Screens.hpp) opens one, from --host or --join or from the title's Host and Join (M6 D24), as its name and look:
//   host          a HostedRoom on --bind:--port (its room thread is net's, so the game starts no thread: P3), with LAN
//                 discovery on UDP 47830, or on 127.0.0.1:0 for a loopback bind (B3), joined over its loopback;
//   join ADDR     ENet to ADDR; join without one lists the LAN's rooms.
// v1.2: every page but the match is a menu page (Menu.hpp) over the title's live scene (AttractScene), driven as the
// title's are (keys, pad, mouse): the LAN list, a connecting and a closed page, and the lobby, whose rows are the
// match's settings (the host's to change with Left and Right; a member sees them as lines), then READY and Leave, with
// the arena's picture and the roster on the right. R toggles ready too. At StartMatch a PracticeScreen plays the match
// on the lobby's match transport (an online LocalMatch), and it goes when the room sends everyone back to the lobby.
// Back, Leave, and Q from every phase, quit, or go back to the title in a run that began there (quitsToTitle). With
// --autodrive it readies by itself 2 s into each lobby visit (the host smoke). Main thread only (P3).
#pragma once

#include "game/app/Screen.hpp"
#include "game/save/Cosmetics.hpp"
#include "game/screens/Screens.hpp"
#include "game/ui/Menu.hpp"
#include "net/Clock.hpp"
#include "net/lobby/Discovery.hpp"
#include "net/model/Wire.hpp"
#include "net/transport/UdpSocket.hpp"
#include "sim/SimTypes.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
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
class ArenaPreviews;
class AttractScene;
class PracticeScreen;

// ---- v1.2: the online pages as menus, built again each frame from what the network says, so tests drive them -------

// The lobby page's items, in order.
enum LobbyItem : int { kLobbyArena, kLobbyLength, kLobbyBots, kLobbyLevel, kLobbyPlayers, kLobbyReady, kLobbyLeave };
// The match's settings as rows (the arena in ArenaIds' order, the length, bots on and off, their level, the most
// players), which the host's Left and Right change and a member's page shows as lines; then READY, which toggles your
// ready, and Leave. READY has the focus.
[[nodiscard]] Menu lobbyPage(const net::LobbyState& lobby);
// What lobbyPage's page asks after `outcome`: the settings its rows show now (Changed, the host's only), your ready
// toggled (Select on READY), or to leave (Select on Leave, or Back).
struct LobbyCommand {
    std::optional<net::LobbySettings> settings;
    bool toggleReady = false;
    bool leave = false;
};
[[nodiscard]] LobbyCommand lobbyCommand(const Menu& page, const net::LobbyState& lobby, MenuOutcome outcome);

// The LAN list: a row per room (its name; its players, arena and state), or while there is none a line saying it looks
// (its dots move with `seconds`); then Refresh and Back.
[[nodiscard]] Menu lanPage(std::span<const net::DiscoveredServer> servers, float seconds);
enum class LanCommand : uint8_t { None, Join, Refresh, Leave }; // Join: servers[page.focus]
[[nodiscard]] LanCommand lanCommand(const Menu& page, std::size_t servers, MenuOutcome outcome);

// The lobby's right side, beside its page laid out as `page` (layoutMenu's, at uiScale): the arena's banner, and under
// it the roster's panel, its header and a row per seat, above the prompt bar.
struct LobbySide {
    UiRect arena, roster;
    std::array<UiRect, sim::kMaxKarts> rows{};
};
[[nodiscard]] LobbySide layoutLobbySide(const MenuLayout& page, int screenW, float uiScale);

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
    void openBrowser();
    void leave(); // to the title, or quits (quitsToTitle)
    void updateLobby(float dtSeconds);
    [[nodiscard]] int pageKind() const; // 0 the LAN list, 1 connecting, 2 the lobby, 3 closed
    [[nodiscard]] Menu buildPage() const;
    void act(MenuOutcome outcome);
    void drawLobbySide(const MenuLayout& layout) const;

    // Teardown runs upwards: the match before the lobby client it was built on, that before its transport, and the
    // HostedRoom (whose loopback the host's clients use) last.
    App& app_;
    OnlineChoice choice_;
    net::SteadyClock ownClock_; // --join's; the host's clients run on the HostedRoom's
    std::unique_ptr<net::HostedRoom> hosted_;
    std::unique_ptr<net::DiscoveryBrowser> browser_;
    std::vector<net::DiscoveredServer> servers_;
    std::unique_ptr<net::EnetTransport> enet_;
    std::unique_ptr<net::LobbyClient> lobby_;
    std::unique_ptr<PracticeScreen> match_;
    std::string failure_;       // why it could not host, find or connect; the lobby's closedReason() otherwise
    float lobbySeconds_ = 0.0f; // in the lobby since it was reached, or since the last match
    int matches_ = 0;
    uint64_t clientViolations_ = 0; // of the matches gone
    // v1.2: the pages. The scene is made again after each match, whose screen re-initialised the renderer.
    std::unique_ptr<AttractScene> scene_;
    std::unique_ptr<ArenaPreviews> previews_; // drawn on the first draw, before the scene's
    Menu page_;
    int kind_ = -1;  // page_'s pageKind()
    int focus_ = -1; // page_'s focus, kept from frame to frame; -1: the page's own
    float seconds_ = 0.0f;
    MenuMotion motion_;
    PointerState pointer_{.wasDown = true}; // a button held as the screen opens is not a click
};

} // namespace kr::game
