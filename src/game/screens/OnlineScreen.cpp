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
#include "game/audio/Sfx.hpp"
#include "game/render/Palette.hpp"
#include "game/save/Progression.hpp"
#include "game/screens/AttractScene.hpp"
#include "game/screens/PracticeScreen.hpp"
#include "game/screens/Screens.hpp"
#include "net/lobby/LobbyClient.hpp"
#include "net/lobby/Room.hpp"
#include "net/model/ArenaIds.hpp"
#include "net/transport/EnetTransport.hpp"
#include "sim/SimTypes.hpp"
#include "sim/tools/BotHook.hpp"
#include "sim/world/Arenas.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <iterator>
#include <limits>
#include <optional>
#include <raylib.h>
#include <span>
#include <stdexcept>
#include <utility>

namespace kr::game {

namespace {

constexpr float kAutoReadySeconds = 2.0f; // --autodrive: after the host smoke's lobby screenshot
constexpr int kTopLevel = 20;             // clampLook at the top level drops only values the catalogue does not have
enum PageKind : int { kLan, kConnecting, kLobby, kClosed };

// Text from the network (a player's or a server's name) as the font can draw it: up to its first NUL, which a full
// field lacks, and any byte outside printable ASCII as '?'. The server sanitises names (D9); this one may not.
template <std::size_t N> std::string printable(const std::array<char, N>& text)
{
    std::string s(text.begin(), std::find(text.begin(), text.end(), '\0'));
    std::replace_if(s.begin(), s.end(), [](char c) { return c < 0x20 || c > 0x7E; }, '?');
    return s;
}

std::optional<sim::ArenaId> simArena(uint8_t id)
{
    for (const net::ArenaEntry& e : net::arenaTable()) {
        if (e.id == id) {
            return sim::parseArenaName(e.name);
        }
    }
    return std::nullopt; // a discovery reply from another version
}

std::string arenaName(uint8_t id)
{
    const std::optional<sim::ArenaId> arena = simArena(id);
    return arena ? std::string(sim::arenaTitle(*arena)) : "arena " + std::to_string(id);
}

// The lengths the lobby offers, and the room's own if it is another (--match-seconds), in order.
std::vector<uint16_t> lengthChoices(uint16_t now)
{
    std::vector<uint16_t> out{120, 180, 300};
    if (std::ranges::find(out, now) == out.end()) {
        out.insert(std::ranges::upper_bound(out, now), now);
    }
    return out;
}

std::string lengthName(uint16_t seconds)
{
    return seconds % 60 == 0 ? std::to_string(seconds / 60) + " min" : std::to_string(seconds) + " s";
}

std::string dots(float seconds)
{
    return std::string(static_cast<std::size_t>(seconds * 2.5f) % 4, '.');
}

MenuItem plain(std::string label, bool enabled = true)
{
    return {std::move(label), {}, 0, enabled};
}

// The pages' moves, from the Menu actions' edges as the title's: the first wins.
MenuNav navFrom(const Input& in)
{
    constexpr std::array<std::pair<Action, MenuNav>, 6> kMoves{{{Action::MenuUp, MenuNav::Up},
                                                                {Action::MenuDown, MenuNav::Down},
                                                                {Action::MenuLeft, MenuNav::Left},
                                                                {Action::MenuRight, MenuNav::Right},
                                                                {Action::MenuSelect, MenuNav::Select},
                                                                {Action::MenuBack, MenuNav::Back}}};
    for (const auto& [action, nav] : kMoves) {
        if (in.pressed(action)) {
            return nav;
        }
    }
    return MenuNav::None;
}

MenuLayout layoutOf(const Menu& m)
{
    const int w = GetScreenWidth(), h = GetScreenHeight();
    return layoutMenu(m, w, h, menuScale(w, h));
}

Color colour(Rgba8 c)
{
    return {c.r, c.g, c.b, c.a};
}

// A seat's swatch: its member's paint, or the seat's colour (a bot's, an empty seat's, and the Seat paint's).
Color swatch(const net::LobbySlot& slot, std::size_t seat)
{
    const KartLook look = clampLook(std::bit_cast<KartLook>(slot.look), kTopLevel);
    for (const Cosmetic& c : cosmetics()) {
        if (slot.kind == net::LobbySlot::Kind::Human && look.paint != 0 && c.slot == CosmeticSlot::Paint &&
            c.index == look.paint) {
            return colour(c.colour);
        }
    }
    return colour(pal::kSeatColors[seat % pal::kSeatColors.size()]);
}

} // namespace

Menu lobbyPage(const net::LobbyState& lobby)
{
    const net::LobbySettings& s = lobby.settings;
    const bool host = lobby.slots[lobby.you].host;
    std::vector<std::string> arenas;
    int arenaAt = 0;
    for (const net::ArenaEntry& e : net::arenaTable()) {
        arenaAt = e.id == s.arenaId ? static_cast<int>(arenas.size()) : arenaAt;
        arenas.push_back(arenaName(e.id));
    }
    const std::vector<uint16_t> seconds = lengthChoices(s.matchSeconds);
    std::vector<std::string> lengths;
    std::ranges::transform(seconds, std::back_inserter(lengths), lengthName);
    const auto row = [host](std::string label, std::vector<std::string> choices, int at) {
        if (host) {
            return MenuItem{std::move(label), std::move(choices), at};
        }
        return MenuItem{std::move(label), {choices[static_cast<std::size_t>(at)]}, 0, false}; // a line to read
    };
    return {"LOBBY",
            {row("Arena", arenas, arenaAt),
             row("Length", lengths, static_cast<int>(std::ranges::find(seconds, s.matchSeconds) - seconds.begin())),
             row("Bots", {"Off", "On"}, s.bots ? 1 : 0),
             row("Bot level", {"Easy", "Normal", "Hard"}, static_cast<int>(s.botLevel)),
             row("Players", {"1", "2", "3", "4", "5", "6", "7", "8"}, std::clamp(s.maxPlayers - 1, 0, 7)),
             {lobby.slots[lobby.you].ready ? "CANCEL READY" : "READY", {}, 0, true, ItemStyle::Primary},
             plain("Leave")},
            kLobbyReady};
}

LobbyCommand lobbyCommand(const Menu& page, const net::LobbyState& lobby, MenuOutcome outcome)
{
    LobbyCommand out;
    if (outcome == MenuOutcome::Back || (outcome == MenuOutcome::Selected && page.focus == kLobbyLeave)) {
        out.leave = true;
    } else if (outcome == MenuOutcome::Selected && page.focus == kLobbyReady) {
        out.toggleReady = true;
    } else if (outcome == MenuOutcome::Changed && lobby.slots[lobby.you].host) {
        const auto at = [&page](int item) { return static_cast<std::size_t>(page.items[item].choice); };
        net::LobbySettings s = lobby.settings;
        s.arenaId = net::arenaTable()[at(kLobbyArena)].id;
        s.matchSeconds = lengthChoices(s.matchSeconds)[at(kLobbyLength)];
        s.bots = at(kLobbyBots) == 1;
        s.botLevel = static_cast<sim::BotLevel>(at(kLobbyLevel));
        s.maxPlayers = static_cast<uint8_t>(at(kLobbyPlayers) + 1);
        out.settings = s;
    }
    return out;
}

Menu lanPage(std::span<const net::DiscoveredServer> servers, float seconds)
{
    Menu m{"LAN GAMES", {}};
    for (const net::DiscoveredServer& server : servers) {
        const net::DiscoveryStatus& st = server.status;
        m.items.push_back(
            {printable(st.name),
             {std::to_string(st.humans) + "/" + std::to_string(st.maxPlayers) + "  " + arenaName(st.arenaId) +
              (st.password ? "  locked" : "") + (st.phase == net::RoomPhase::Match ? "  playing" : "")}});
    }
    if (servers.empty()) {
        m.items.push_back(plain("Looking for games on your network" + dots(seconds), false));
    }
    m.items.push_back(plain("Refresh"));
    m.items.push_back(plain("Back"));
    m.focus = servers.empty() ? 1 : 0;
    return m;
}

LanCommand lanCommand(const Menu& page, std::size_t servers, MenuOutcome outcome)
{
    if (outcome == MenuOutcome::Back) {
        return LanCommand::Leave;
    }
    if (outcome != MenuOutcome::Selected) {
        return LanCommand::None;
    }
    const auto focus = static_cast<std::size_t>(page.focus);
    if (focus < servers) {
        return LanCommand::Join;
    }
    return focus == std::max<std::size_t>(servers, 1) ? LanCommand::Refresh : LanCommand::Leave;
}

LobbySide layoutLobbySide(const MenuLayout& page, int screenW, float s)
{
    float right = 0.0f;
    for (const UiRect& r : page.items) {
        right = std::max(right, r.x + r.w);
    }
    LobbySide side;
    const float x = right + 72.0f * s,
                w = static_cast<float>(screenW) - 48.0f * s - x; // clear of a focused row's growth
    const float top = page.title.y, bottom = page.promptBar.y - 24.0f * s;
    side.arena = {x, top, w, 200.0f * s};
    side.roster = {x, top + 224.0f * s, w, bottom - top - 224.0f * s};
    const float header = 56.0f * s, rowH = (side.roster.h - header - 12.0f * s) / static_cast<float>(sim::kMaxKarts);
    for (std::size_t i = 0; i < side.rows.size(); ++i) {
        side.rows[i] = {x + 12.0f * s, side.roster.y + header + static_cast<float>(i) * rowH, w - 24.0f * s,
                        rowH - 6.0f * s};
    }
    return side;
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
    // The scene's seed: fixed under --fixed-step, so that screenshots repeat; else a new arena each time, as the title.
    scene_ = std::make_unique<AttractScene>(
        app_, o.fixedStep ? 1u : static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()));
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
        openBrowser();
    }
}

OnlineScreen::~OnlineScreen() = default;

const net::Clock& OnlineScreen::clock() const
{
    return hosted_ != nullptr ? hosted_->clock() : ownClock_;
}

void OnlineScreen::openBrowser()
{
    servers_.clear();
    browser_ = net::DiscoveryBrowser::open(net::broadcastAddress(net::kDiscoveryPort));
    if (!browser_) {
        failure_ = "cannot search the LAN";
    }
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
        // The match's screen initialised the renderer with its arena: a new scene initialises it again.
        scene_ = std::make_unique<AttractScene>(app_, app_.options().fixedStep ? 1u : static_cast<uint64_t>(matches_));
    }
}

void OnlineScreen::leave()
{
    if (quitsToTitle(app_.options())) {
        app_.setScreen(makeTitleScreen(app_)); // this screen, and the room it may host, go at the end of the frame
    } else {
        app_.quit();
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
    seconds_ += dtSeconds;
    if (browser_ != nullptr) {
        const int64_t now = clock().nowUs();
        browser_->pump(now);
        servers_ = browser_->servers(now);
    }
    if (lobby_ != nullptr && lobby_->state() == net::LobbyClient::State::Lobby) {
        updateLobby(dtSeconds);
    }
    if (const int kind = pageKind(); kind != kind_) {
        changePage(motion_, page_, layoutOf(page_));
        kind_ = kind;
        focus_ = -1;
    }
    page_ = buildPage();
    const Input& in = app_.input();
    const DeviceState& d = in.state();
    const MenuOutcome keys = navigate(page_, navFrom(in));
    const MenuOutcome mouse = point(page_, layoutOf(page_), {d.mouseX, d.mouseY, d.mouseMoved, d.mouseLeft}, pointer_);
    focus_ = page_.focus;
    act(keys != MenuOutcome::None ? keys : mouse);
    stepMotion(motion_, page_, dtSeconds);
    scene_->update(dtSeconds);
    if (in.pressed(Action::Quit)) {
        leave();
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
    if (IsKeyPressed(KEY_R) || (autoReady && !ready)) { // R: a shortcut for READY (raylib's: Key has no R)
        lobby_->setReady(!ready);
    }
}

int OnlineScreen::pageKind() const
{
    if (closed()) {
        return kClosed;
    }
    if (lobby_ == nullptr) {
        return kLan;
    }
    return lobby_->lobby() ? kLobby : kConnecting;
}

Menu OnlineScreen::buildPage() const
{
    Menu m;
    switch (pageKind()) {
    case kLan:
        m = lanPage(servers_, seconds_);
        break;
    case kConnecting:
        m = {"CONNECTING", {plain("Joining the room" + dots(seconds_), false), plain("Cancel")}, 1};
        break;
    case kLobby:
        m = lobbyPage(*lobby_->lobby());
        break;
    default:
        m = {"DISCONNECTED",
             {plain(failure_.empty() ? std::string(lobby_->closedReason()) : failure_, false),
              {quitsToTitle(app_.options()) ? "BACK TO TITLE" : "QUIT", {}, 0, true, ItemStyle::Primary}},
             1};
        break;
    }
    if (focus_ >= 0 && static_cast<std::size_t>(focus_) < m.items.size() &&
        m.items[static_cast<std::size_t>(focus_)].enabled) {
        m.focus = focus_;
    }
    return m;
}

void OnlineScreen::act(MenuOutcome outcome)
{
    if (SfxBank* const sfx = app_.sfx(); sfx != nullptr && outcome != MenuOutcome::None) {
        sfx->play(outcome == MenuOutcome::Back    ? SfxId::UiBack
                  : outcome == MenuOutcome::Moved ? SfxId::UiMove
                                                  : SfxId::UiSelect,
                  0.5f, 1.0f);
    }
    switch (kind_) {
    case kLan:
        switch (lanCommand(page_, servers_.size(), outcome)) {
        case LanCommand::Join: {
            const net::NetAddress server = servers_[static_cast<std::size_t>(page_.focus)].game;
            browser_.reset();
            servers_.clear();
            connect(server);
            break;
        }
        case LanCommand::Refresh:
            openBrowser();
            break;
        case LanCommand::Leave:
            leave();
            break;
        case LanCommand::None:
            break;
        }
        break;
    case kLobby: {
        const net::LobbyState& lobby = *lobby_->lobby();
        const LobbyCommand c = lobbyCommand(page_, lobby, outcome);
        if (c.settings) {
            static_cast<void>(lobby_->setSettings(*c.settings)); // the host's, in the lobby phase
        }
        if (c.toggleReady) {
            lobby_->setReady(!lobby.slots[lobby.you].ready);
        }
        if (c.leave) {
            leave();
        }
        break;
    }
    default: // connecting and closed: Cancel, Back to title or Quit, or Back
        if (outcome == MenuOutcome::Selected || outcome == MenuOutcome::Back) {
            leave();
        }
        break;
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

void OnlineScreen::draw()
{
    if (match_ != nullptr) {
        match_->draw();
        return;
    }
    if (previews_ == nullptr) {
        previews_ =
            std::make_unique<ArenaPreviews>(app_); // before the scene's first draw: both initialise the renderer
    }
    scene_->draw();
    MenuChrome c; // the profile chip, as the title's (Progression: level L from 50 L (L - 1) XP)
    c.player = choice_.name;
    const uint32_t xp = app_.profile().xp;
    c.level = levelForXp(xp);
    const auto start = [](int level) { return 50u * static_cast<uint32_t>(level) * static_cast<uint32_t>(level - 1); };
    if (c.level == levelForXp(std::numeric_limits<uint32_t>::max())) {
        c.xp = 1.0f;
        c.xpText = "Top level";
    } else {
        const uint32_t into = xp - start(c.level), span = start(c.level + 1) - start(c.level);
        c.xp = static_cast<float>(into) / static_cast<float>(span);
        c.xpText = std::to_string(into) + " / " + std::to_string(span) + " XP";
    }
    c.gamepad = app_.input().lastDevice() == Device::Gamepad;
    c.reducedMotion = app_.settings().reducedMotion;
    const MenuLayout layout = layoutOf(page_);
    if (kind_ == kLobby) {
        DrawRectangle(0, 0, GetScreenWidth(), GetScreenHeight(), Color{6, 8, 20, 110}); // the roster sits on the scene
    }
    drawMenu(page_, layout, motion_, c);
    if (kind_ == kLobby) {
        drawLobbySide(layout);
    }
}

void OnlineScreen::drawLobbySide(const MenuLayout& layout) const
{
    const net::LobbyState& lobby = *lobby_->lobby();
    const float s = menuScale(GetScreenWidth(), GetScreenHeight());
    const LobbySide side = layoutLobbySide(layout, GetScreenWidth(), s);
    const float px = layout.smallPx, pad = 18.0f * s;

    // The arena: its picture, its name on a band, and over it the countdown or the match on.
    drawMenuPanel(side.arena, 16.0f * s, s);
    const UiRect picture{side.arena.x + 6.0f * s, side.arena.y + 6.0f * s, side.arena.w - 12.0f * s,
                         side.arena.h - 12.0f * s};
    if (const std::optional<sim::ArenaId> arena = simArena(lobby.settings.arenaId);
        !arena || previews_ == nullptr || !previews_->draw(*arena, picture)) {
        DrawRectangleRec({picture.x, picture.y, picture.w, picture.h}, Color{40, 60, 96, 255});
    }
    const UiRect band{picture.x, picture.y + picture.h - 52.0f * s, picture.w, 52.0f * s};
    DrawRectangleRec({band.x, band.y, band.w, band.h}, Color{8, 10, 26, 170});
    drawMenuText(arenaName(lobby.settings.arenaId), {band.x + pad, band.y, band.w - 2.0f * pad, band.h}, layout.itemPx,
                 MenuTone::Ink);
    std::string banner;
    if (lobby.phase == net::RoomPhase::Countdown) {
        banner = "STARTING IN " + std::to_string((lobby.countdownTicks + sim::kTickHz - 1) / sim::kTickHz);
    } else if (lobby.phase == net::RoomPhase::Match) {
        banner = "MATCH ON - YOU PLAY THE NEXT";
    }
    if (!banner.empty()) {
        const float h = 84.0f * s, w = std::min(picture.w - 2.0f * pad, 620.0f * s);
        const UiRect pill{picture.x + (picture.w - w) / 2.0f, picture.y + (band.y - picture.y - h) / 2.0f, w, h};
        drawMenuPanel(pill, h / 2.0f, s, true);
        drawMenuText(banner, pill, layout.titlePx * 0.8f, MenuTone::Dark, 0);
    }

    // The roster: a row per seat, its kart's swatch, its name, and its badges.
    drawMenuPanel(side.roster, 16.0f * s, s);
    int humans = 0;
    for (const net::LobbySlot& slot : lobby.slots) {
        humans += slot.kind == net::LobbySlot::Kind::Human ? 1 : 0;
    }
    const UiRect head{side.roster.x + pad, side.roster.y, side.roster.w - 2.0f * pad, 56.0f * s};
    drawMenuText(printable(lobby.serverName), {head.x, head.y, head.w * 0.6f, head.h}, layout.itemPx, MenuTone::Ink);
    drawMenuText(std::to_string(humans) + "/" + std::to_string(lobby.settings.maxPlayers) + " players" +
                     (hosted_ != nullptr ? "  port " + std::to_string(hosted_->port()) : std::string()),
                 {head.x + head.w * 0.6f, head.y, head.w * 0.4f, head.h}, px, MenuTone::Dim, 1);
    for (std::size_t i = 0; i < side.rows.size(); ++i) {
        const net::LobbySlot& slot = lobby.slots[i];
        const UiRect& r = side.rows[i];
        const Rectangle row{r.x, r.y, r.w, r.h};
        const bool you = i == lobby.you;
        DrawRectangleRounded(row, 0.3f, 6, you ? Color{255, 198, 58, 50} : Color{255, 255, 255, 14});
        if (you) {
            DrawRectangleRoundedLinesEx(row, 0.3f, 6, 2.0f * s, Color{255, 198, 58, 220});
        }
        const float radius = r.h * 0.3f;
        const Vector2 centre{r.x + pad + radius, r.y + r.h / 2.0f};
        if (slot.kind == net::LobbySlot::Kind::Empty) {
            DrawCircleLinesV(centre, radius, Color{190, 186, 214, 140});
        } else {
            DrawCircleV(centre, radius, swatch(slot, i));
            DrawCircleLinesV(centre, radius, Color{255, 255, 255, 160});
        }
        const float x = centre.x + radius + pad;
        const std::string name = slot.kind == net::LobbySlot::Kind::Human ? printable(slot.name)
                                 : slot.kind == net::LobbySlot::Kind::Bot ? "Bot " + std::to_string(i + 1)
                                                                          : "Open";
        drawMenuText(name + (you ? "  (you)" : ""), {x, r.y, r.w * 0.55f, r.h}, px,
                     slot.kind == net::LobbySlot::Kind::Human ? MenuTone::Ink : MenuTone::Dim);
        // The badges, right to left: READY (or waiting, or BOT), then HOST.
        float right = r.x + r.w - pad;
        const auto badge = [&](const std::string& text, bool accent) {
            const float w = 120.0f * s, h = r.h * 0.66f;
            const UiRect b{right - w, r.y + (r.h - h) / 2.0f, w, h};
            if (accent) {
                drawMenuPanel(b, h / 2.0f, s, true);
            } else {
                DrawRectangleRounded({b.x, b.y, b.w, b.h}, 1.0f, 8, Color{0, 0, 0, 90});
            }
            drawMenuText(text, b, px * 0.85f, accent ? MenuTone::Dark : MenuTone::Dim, 0);
            right -= w + 10.0f * s;
        };
        if (slot.kind == net::LobbySlot::Kind::Bot ||
            (slot.kind == net::LobbySlot::Kind::Empty && lobby.settings.bots)) {
            badge(slot.kind == net::LobbySlot::Kind::Bot ? "BOT" : "BOT FILL", false); // bots take the open seats
        } else if (slot.kind == net::LobbySlot::Kind::Human) {
            badge(slot.ready ? "READY" : "WAITING", slot.ready);
            if (slot.host) {
                badge("HOST", false);
            }
        }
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
