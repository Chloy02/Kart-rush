// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/screens/OnlineScreen.hpp"

#include "bots/BotFactory.hpp"
#include "core/Log.hpp"
#include "game/app/App.hpp"
#include "game/app/Automation.hpp"
#include "game/app/Input.hpp"
#include "game/app/InputMap.hpp"
#include "game/app/LaunchOptions.hpp"
#include "game/app/LocalMatch.hpp"
#include "game/screens/PracticeScreen.hpp"
#include "game/screens/Screens.hpp"
#include "net/lobby/LobbyClient.hpp"
#include "net/lobby/Room.hpp"
#include "net/model/ArenaIds.hpp"
#include "net/transport/EnetTransport.hpp"
#include "sim/SimTypes.hpp"
#include "sim/tools/BotHook.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <optional>
#include <raylib.h>
#include <span>
#include <stdexcept>
#include <utility>

namespace kr::game {

namespace {

constexpr float kAutoReadySeconds = 2.0f; // --autodrive: after the host smoke's lobby screenshot
constexpr int kTopLevel = 20;             // clampLook at the top level drops only values the catalogue does not have

// Text from the network (a player's or a server's name) as the font can draw it: up to its first NUL, which a full
// field lacks, and any byte outside printable ASCII as '?'. The server sanitises names (D9); this one may not.
template <std::size_t N> std::string printable(const std::array<char, N>& text)
{
    std::string s(text.begin(), std::find(text.begin(), text.end(), '\0'));
    std::replace_if(s.begin(), s.end(), [](char c) { return c < 0x20 || c > 0x7E; }, '?');
    return s;
}

std::string arenaName(uint8_t id)
{
    for (const net::ArenaEntry& e : net::arenaTable()) {
        if (e.id == id) {
            return std::string(e.name);
        }
    }
    return "arena " + std::to_string(id); // a discovery reply from another version
}

// Enter going down, but not Alt + Enter, which is fullscreen. raylib's keys here and below: Key has no R or digits.
bool enterPressed()
{
    return IsKeyPressed(KEY_ENTER) && !IsKeyDown(KEY_LEFT_ALT) && !IsKeyDown(KEY_RIGHT_ALT);
}

} // namespace

net::LobbySettings cycleSetting(net::LobbySettings s, int key)
{
    switch (key) {
    case 1: { // the next arena in the table, and after the last the first
        const std::span<const net::ArenaEntry> arenas = net::arenaTable();
        const auto at =
            std::find_if(arenas.begin(), arenas.end(), [&s](const net::ArenaEntry& e) { return e.id == s.arenaId; });
        s.arenaId = at == arenas.end() || at + 1 == arenas.end() ? arenas.front().id : (at + 1)->id;
        break;
    }
    case 2: { // the next length; one off the list (--match-seconds) goes to the next on it, or the first
        constexpr std::array<uint16_t, 3> kLengths{120, 180, 300};
        const auto* const next = std::upper_bound(kLengths.begin(), kLengths.end(), s.matchSeconds);
        s.matchSeconds = next == kLengths.end() ? kLengths.front() : *next;
        break;
    }
    case 3:
        s.bots = !s.bots;
        break;
    case 4:
        s.botLevel = static_cast<sim::BotLevel>((static_cast<int>(s.botLevel) + 1) % 3); // easy, normal, hard
        break;
    case 5:
        s.maxPlayers = static_cast<uint8_t>(s.maxPlayers % sim::kMaxKarts + 1);
        break;
    default:
        break;
    }
    return s;
}

std::array<KartLook, sim::kMaxKarts> rosterLooks(const net::LobbyState& lobby)
{
    std::array<KartLook, sim::kMaxKarts> looks{};
    for (std::size_t i = 0; i < looks.size(); ++i) {
        if (lobby.slots[i].kind == net::LobbySlot::Kind::Human) {
            looks[i] = clampLook(std::bit_cast<KartLook>(lobby.slots[i].look), kTopLevel);
        }
    }
    return looks;
}

OnlineScreen::OnlineScreen(App& app, OnlineChoice choice) : app_(app), choice_(std::move(choice))
{
    const LaunchOptions& o = app_.options();
    if (choice_.host) {
        const std::optional<net::NetAddress> bind = net::resolveAddress(o.bind, o.port);
        if (!bind) {
            failure_ = "cannot host on " + o.bind;
            return;
        }
        net::HostConfig cfg;
        cfg.bind = *bind;
        cfg.discovery = net::anyAddress(net::kDiscoveryPort); // HostedRoom keeps a loopback host's on 127.0.0.1 (B3)
        cfg.room.password = o.password;
        cfg.room.settings.matchSeconds = static_cast<uint16_t>(o.matchSeconds);
        cfg.room.settings.botLevel = o.botLevel;
        cfg.room.bots = bots::botFactory();
        try {
            hosted_ = std::make_unique<net::HostedRoom>(std::move(cfg));
        } catch (const std::runtime_error& e) {
            failure_ = e.what();
            return;
        }
        const std::optional<net::NetAddress> discovery = hosted_->discoveryAddress();
        KR_LOG_INFO("hosting on %s:%u, LAN discovery on %s", o.bind.c_str(), static_cast<unsigned>(hosted_->port()),
                    discovery ? discovery->toString().c_str() : "nothing");
        joinLobby(hosted_->hostClientTransport());
    } else if (!choice_.joinAddress.empty()) {
        // A DNS name blocks here, before play starts (UdpSocket.hpp).
        const std::optional<net::NetAddress> server = net::resolveAddress(choice_.joinAddress, o.port);
        if (!server) {
            failure_ = "cannot find " + choice_.joinAddress;
            return;
        }
        connect(*server);
    } else {
        browser_ = net::DiscoveryBrowser::open(net::broadcastAddress(net::kDiscoveryPort));
        if (!browser_) {
            failure_ = "cannot search the LAN";
        }
    }
}

OnlineScreen::~OnlineScreen() = default;

const net::Clock& OnlineScreen::clock() const
{
    return hosted_ != nullptr ? hosted_->clock() : ownClock_;
}

void OnlineScreen::connect(net::NetAddress server)
{
    enet_ = net::EnetTransport::connect(server);
    if (!enet_) {
        failure_ = "cannot connect to " + server.toString();
        return;
    }
    KR_LOG_INFO("joining %s", server.toString().c_str());
    joinLobby(*enet_);
}

void OnlineScreen::joinLobby(net::Transport& transport)
{
    const net::LobbyClientConfig cfg{choice_.name, app_.options().password,
                                     std::bit_cast<net::KartLookBytes>(choice_.look)};
    lobby_ = std::make_unique<net::LobbyClient>(transport, cfg, clock());
}

bool OnlineScreen::closed() const
{
    return !failure_.empty() || (lobby_ != nullptr && lobby_->state() == net::LobbyClient::State::Closed);
}

void OnlineScreen::endMatch()
{
    if (match_ != nullptr) {
        clientViolations_ += match_->match().clientOwnerThreadViolations();
        match_.reset();
        lobbySeconds_ = 0.0f;
    }
}

void OnlineScreen::update(float dtSeconds)
{
    if (lobby_ != nullptr) {
        lobby_->pump();
        if (const std::optional<net::StartMatch> start = lobby_->takeStart()) {
            endMatch(); // a ReturnToLobby and the next StartMatch in one pump
            LocalMatchConfig cfg = matchConfigFrom(app_.options());
            cfg.online = &lobby_->matchTransport();
            cfg.onlineClock = &clock();
            cfg.start = *start;
            if (const std::optional<net::LobbyState>& roster = lobby_->lobby()) {
                cfg.looks = rosterLooks(*roster);
            }
            match_ = std::make_unique<PracticeScreen>(app_, std::move(cfg));
            ++matches_;
        } else if (lobby_->state() != net::LobbyClient::State::Match) {
            endMatch(); // back in the lobby, or the connection is gone
        }
    }
    if (match_ != nullptr) {
        match_->update(dtSeconds);
        return;
    }
    if (browser_ != nullptr) {
        browse();
    } else if (lobby_ != nullptr && lobby_->state() == net::LobbyClient::State::Lobby) {
        updateLobby(dtSeconds);
    }
    if (app_.input().pressed(Action::Quit) || (closed() && enterPressed())) {
        if (quitsToTitle(app_.options())) {
            app_.setScreen(makeTitleScreen(app_)); // this screen, and the room it may host, go at the end of the frame
        } else {
            app_.quit();
        }
    }
}

void OnlineScreen::browse()
{
    const int64_t now = clock().nowUs();
    browser_->pump(now);
    servers_ = browser_->servers(now);
    if (servers_.empty()) {
        return;
    }
    selected_ = std::min(selected_, servers_.size() - 1);
    if (IsKeyPressed(KEY_DOWN)) {
        selected_ = (selected_ + 1) % servers_.size();
    }
    if (IsKeyPressed(KEY_UP)) {
        selected_ = (selected_ + servers_.size() - 1) % servers_.size();
    }
    if (enterPressed()) {
        const net::NetAddress server = servers_[selected_].game;
        browser_.reset();
        servers_.clear();
        connect(server);
    }
}

void OnlineScreen::updateLobby(float dtSeconds)
{
    const std::optional<net::LobbyState>& lobby = lobby_->lobby();
    if (!lobby) {
        return;
    }
    const bool ready = lobby->slots[lobby->you].ready;
    // Once in each lobby visit: the frame that crosses kAutoReadySeconds.
    const bool autoReady =
        app_.options().autodrive && lobbySeconds_ < kAutoReadySeconds && lobbySeconds_ + dtSeconds >= kAutoReadySeconds;
    lobbySeconds_ += dtSeconds;
    if (IsKeyPressed(KEY_R) || (autoReady && !ready)) {
        lobby_->setReady(!ready);
    }
    for (int key = 1; key <= 5; ++key) {
        if (IsKeyPressed(KEY_ZERO + key)) {
            static_cast<void>(lobby_->setSettings(cycleSetting(lobby->settings, key))); // the host's, in the lobby
        }
    }
}

const char* OnlineScreen::phase() const
{
    if (closed()) {
        return "closed";
    }
    if (lobby_ == nullptr) {
        return "browse";
    }
    switch (lobby_->state()) {
    case net::LobbyClient::State::Connecting:
        return "connecting";
    case net::LobbyClient::State::Lobby:
        return "lobby";
    case net::LobbyClient::State::Match:
        return "match";
    case net::LobbyClient::State::Closed:
        break;
    }
    return "closed";
}

std::vector<std::string> OnlineScreen::lines() const
{
    if (closed()) {
        return {"DISCONNECTED", failure_.empty() ? std::string(lobby_->closedReason()) : failure_, "",
                "ENTER OR Q: QUIT"};
    }
    if (lobby_ == nullptr) {
        std::vector<std::string> out{"MATCHES ON THE LAN"};
        if (servers_.empty()) {
            out.emplace_back("searching...");
        }
        for (std::size_t i = 0; i < servers_.size(); ++i) {
            const net::DiscoveryStatus& s = servers_[i].status;
            out.push_back(std::string(i == selected_ ? "> " : "  ") + printable(s.name) + "  " +
                          servers_[i].game.toString() + "  " + std::to_string(s.humans) + "/" +
                          std::to_string(s.maxPlayers) + " players  " + arenaName(s.arenaId) +
                          (s.password ? "  password" : "") + (s.phase == net::RoomPhase::Match ? "  playing" : ""));
        }
        out.emplace_back("");
        out.emplace_back("UP AND DOWN: PICK   ENTER: JOIN   Q: QUIT");
        return out;
    }
    const std::optional<net::LobbyState>& lobby = lobby_->lobby();
    if (!lobby) {
        return {"CONNECTING..."};
    }
    std::vector<std::string> out{
        printable(lobby->serverName) +
        (hosted_ != nullptr ? "  (hosting on port " + std::to_string(hosted_->port()) + ")" : std::string())};
    for (uint8_t i = 0; i < sim::kMaxKarts; ++i) {
        const net::LobbySlot& slot = lobby->slots[i];
        std::string row = "KART " + std::to_string(i + 1) + "  ";
        switch (slot.kind) {
        case net::LobbySlot::Kind::Empty:
            row += "-";
            break;
        case net::LobbySlot::Kind::Bot:
            row += "bot";
            break;
        case net::LobbySlot::Kind::Human:
            row += printable(slot.name) + (slot.ready ? "  READY" : "") + (slot.host ? "  HOST" : "");
            break;
        }
        out.push_back(row + (i == lobby->you ? "  (YOU)" : ""));
    }
    const net::LobbySettings& s = lobby->settings;
    out.push_back(arenaName(s.arenaId) + "   " + std::to_string(s.matchSeconds) + " s   bots " +
                  (s.bots ? std::string(sim::botLevelName(s.botLevel)) : "off") + "   up to " +
                  std::to_string(s.maxPlayers) + " players");
    if (lobby->phase == net::RoomPhase::Countdown) {
        out.push_back("STARTING IN " + std::to_string((lobby->countdownTicks + sim::kTickHz - 1) / sim::kTickHz));
    } else if (lobby->phase == net::RoomPhase::Match) {
        out.emplace_back("A MATCH IS ON: YOU PLAY IN THE NEXT ONE");
    }
    out.push_back(std::string("R: READY") +
                  (lobby->slots[lobby->you].host ? "   1 ARENA  2 LENGTH  3 BOTS  4 BOT LEVEL  5 PLAYERS" : "") +
                  "   Q: QUIT");
    return out;
}

void OnlineScreen::draw()
{
    if (match_ != nullptr) {
        match_->draw();
        return;
    }
    ClearBackground(Color{18, 22, 30, 255});
    const int line = std::max(GetScreenHeight() / 18, 12); // the lobby's 13 lines fit the smallest window, 640 x 360
    const std::vector<std::string> text = lines();
    for (std::size_t i = 0; i < text.size(); ++i) {
        DrawText(text[i].c_str(), line, line + static_cast<int>(i) * line, line * 3 / 4,
                 i == 0 ? Color{255, 200, 60, 255} : RAYWHITE);
    }
}

std::string OnlineScreen::telemetry() const
{
    int humans = 0;
    if (lobby_ != nullptr && lobby_->lobby()) {
        for (const net::LobbySlot& slot : lobby_->lobby()->slots) {
            humans += slot.kind == net::LobbySlot::Kind::Human ? 1 : 0;
        }
    }
    const std::string own = std::string("{\"phase\":\"") + phase() + "\",\"humans\":" + std::to_string(humans) +
                            ",\"in_match\":" + (match_ != nullptr ? "true" : "false") + "}";
    return match_ != nullptr ? jsonMerge(own, match_->telemetry()) : own;
}

std::string OnlineScreen::finish()
{
    const uint64_t violations =
        clientViolations_ + (match_ != nullptr ? match_->match().clientOwnerThreadViolations() : 0);
    return "{\"client_owner_thread_violations\":" + std::to_string(violations) +
           ",\"matches\":" + std::to_string(matches_) + "}";
}

bool OnlineScreen::ready() const
{
    return match_ != nullptr && match_->ready();
}

std::unique_ptr<Screen> makeOnlineScreen(App& app, OnlineChoice choice)
{
    return std::make_unique<OnlineScreen>(app, std::move(choice));
}

} // namespace kr::game
