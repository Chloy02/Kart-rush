// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// v1.2: the online screens' pages as menus (OnlineScreen.hpp): the lobby's (the host's settings rows, a member's lines,
// READY and Leave), the LAN list's, and the lobby's right side beside the page at 720p and 1080p.
#include "game/screens/OnlineScreen.hpp"
#include "game/ui/Menu.hpp"
#include "net/model/ArenaIds.hpp"
#include "net/model/Wire.hpp"
#include "net/transport/Transport.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <optional>
#include <span>
#include <utility>
#include <vector>

using kr::game::kLobbyArena;
using kr::game::kLobbyLeave;
using kr::game::kLobbyLength;
using kr::game::kLobbyReady;
using kr::game::LanCommand;
using kr::game::Menu;
using kr::game::MenuNav;
using kr::game::MenuOutcome;
using kr::game::UiRect;

namespace {

kr::net::LobbyState lobbyAs(bool host)
{
    kr::net::LobbyState lobby;
    lobby.you = host ? 0 : 1;
    lobby.slots[0].kind = kr::net::LobbySlot::Kind::Human;
    lobby.slots[0].host = true;
    lobby.slots[1].kind = kr::net::LobbySlot::Kind::Human;
    for (size_t i = 2; i < lobby.slots.size(); ++i) {
        lobby.slots[i].kind = kr::net::LobbySlot::Kind::Bot;
    }
    return lobby;
}

// One move on the lobby's page, as the screen makes it: navigate, then what the page asks.
kr::game::LobbyCommand press(Menu& page, const kr::net::LobbyState& lobby, MenuNav nav)
{
    return kr::game::lobbyCommand(page, lobby, kr::game::navigate(page, nav));
}

bool inside(const UiRect& r, float w, float h)
{
    return r.x >= 0.0f && r.y >= 0.0f && r.x + r.w <= w && r.y + r.h <= h && r.w > 0.0f && r.h > 0.0f;
}

bool overlap(const UiRect& a, const UiRect& b)
{
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

} // namespace

TEST_SUITE("game/online-pages") {
TEST_CASE("v1.2: the host's Left and Right change every setting, both ways, always to values the wire takes")
{
    const kr::net::LobbyState lobby = lobbyAs(true);
    Menu page = kr::game::lobbyPage(lobby);
    CHECK(page.focus == kLobbyReady);
    CHECK(page.items[kLobbyReady].label == "READY");
    page.focus = kLobbyArena;
    const kr::game::LobbyCommand next = press(page, lobby, MenuNav::Right);
    REQUIRE(next.settings.has_value());
    CHECK(next.settings->arenaId == kr::net::arenaTable()[1].id);
    page = kr::game::lobbyPage(lobby);
    page.focus = kLobbyArena;
    CHECK(press(page, lobby, MenuNav::Left).settings->arenaId == kr::net::arenaTable().back().id); // wraps

    kr::net::LobbyState odd = lobby; // --match-seconds 20: off the list, which takes it in, in order
    odd.settings.matchSeconds = 20;
    page = kr::game::lobbyPage(odd);
    CHECK(page.items[kLobbyLength].choices.front() == "20 s");
    page.focus = kLobbyLength;
    CHECK(press(page, odd, MenuNav::Right).settings->matchSeconds == 120);

    // Every row's every step encodes and decodes.
    kr::net::LobbyState walked = lobby;
    for (int i = 0; i < 60; ++i) {
        page = kr::game::lobbyPage(walked);
        page.focus = i % 5;
        const kr::game::LobbyCommand c = press(page, walked, i % 3 == 0 ? MenuNav::Left : MenuNav::Right);
        REQUIRE(c.settings.has_value());
        walked.settings = *c.settings;
        std::array<uint8_t, kr::net::kMaxPacketPayload> buffer{};
        const size_t size = kr::net::encode(kr::net::SettingsMsg{walked.settings}, buffer);
        kr::net::SettingsMsg back;
        CHECK(kr::net::decode(std::span<const uint8_t>(buffer).first(size), back));
    }
}

TEST_CASE("v1.2: a member sees the settings as lines it cannot change; READY toggles and Leave leaves for both")
{
    for (const bool host : {true, false}) {
        CAPTURE(host);
        kr::net::LobbyState lobby = lobbyAs(host);
        Menu page = kr::game::lobbyPage(lobby);
        if (!host) {
            for (int i = 0; i < kLobbyReady; ++i) {
                CHECK_FALSE(page.items[static_cast<size_t>(i)].enabled);
                CHECK(page.items[static_cast<size_t>(i)].choices.size() == 1);
            }
            CHECK(press(page, lobby, MenuNav::Left).settings == std::nullopt);
            CHECK(press(page, lobby, MenuNav::Up).settings == std::nullopt);
            CHECK(page.focus == kLobbyLeave); // up from READY skips the lines, round to Leave
            CHECK(kr::game::lobbyCommand(page, lobby, MenuOutcome::Changed).settings == std::nullopt);
            page.focus = kLobbyReady;
        }
        CHECK(press(page, lobby, MenuNav::Select).toggleReady);
        lobby.slots[lobby.you].ready = true;
        CHECK(kr::game::lobbyPage(lobby).items[kLobbyReady].label == "CANCEL READY");
        page = kr::game::lobbyPage(lobby);
        CHECK(press(page, lobby, MenuNav::Down).leave == false);
        CHECK(page.focus == kLobbyLeave);
        CHECK(press(page, lobby, MenuNav::Select).leave);
        CHECK(press(page, lobby, MenuNav::Back).leave);
    }
}

TEST_CASE("v1.2: the LAN list: a row per room joins it; with none, a line that looks, then Refresh and Back")
{
    Menu empty = kr::game::lanPage({}, 0.0f);
    REQUIRE(empty.items.size() == 3);
    CHECK_FALSE(empty.items[0].enabled);
    CHECK(empty.focus == 1);
    CHECK(kr::game::lanCommand(empty, 0, kr::game::navigate(empty, MenuNav::Select)) == LanCommand::Refresh);
    CHECK(kr::game::lanCommand(empty, 0, kr::game::navigate(empty, MenuNav::Down)) == LanCommand::None);
    CHECK(kr::game::lanCommand(empty, 0, kr::game::navigate(empty, MenuNav::Select)) == LanCommand::Leave);
    CHECK(kr::game::lanCommand(empty, 0, MenuOutcome::Back) == LanCommand::Leave);

    std::vector<kr::net::DiscoveredServer> servers(2);
    servers[1].status.humans = 3;
    servers[1].status.name = {'D', 'e', 'n'};
    Menu page = kr::game::lanPage(servers, 0.0f);
    REQUIRE(page.items.size() == 4);
    CHECK(page.focus == 0);
    CHECK(page.items[1].label == "Den");
    CHECK(page.items[1].choices.front().starts_with("3/8"));
    CHECK(kr::game::lanCommand(page, servers.size(), kr::game::navigate(page, MenuNav::Down)) == LanCommand::None);
    CHECK(kr::game::lanCommand(page, servers.size(), kr::game::navigate(page, MenuNav::Select)) == LanCommand::Join);
    CHECK(page.focus == 1); // the screen joins servers[page.focus]
    page.focus = 2;
    CHECK(kr::game::lanCommand(page, servers.size(), kr::game::navigate(page, MenuNav::Select)) == LanCommand::Refresh);
}

TEST_CASE("v1.2: the lobby's page, arena banner and roster fit the screen and keep apart, at 720p and 1080p")
{
    for (const auto& [w, h] : std::array<std::pair<int, int>, 3>{{{1280, 720}, {1920, 1080}, {1024, 768}}}) {
        for (const bool host : {true, false}) {
            CAPTURE(w);
            CAPTURE(host);
            const float s = kr::game::menuScale(w, h);
            const Menu page = kr::game::lobbyPage(lobbyAs(host));
            const kr::game::MenuLayout l = kr::game::layoutMenu(page, w, h, s);
            const kr::game::LobbySide side = kr::game::layoutLobbySide(l, w, s);
            const auto fw = static_cast<float>(w), fh = static_cast<float>(h);
            CHECK(inside(side.arena, fw, fh));
            CHECK(inside(side.roster, fw, fh));
            CHECK_FALSE(overlap(side.arena, side.roster));
            CHECK_FALSE(overlap(side.roster, l.promptBar));
            for (const UiRect& item : l.items) {
                CHECK(inside(item, fw, fh));
                CHECK_FALSE(overlap(item, side.arena));
                CHECK_FALSE(overlap(item, side.roster));
                CHECK_FALSE(overlap(item, l.promptBar));
            }
            for (size_t i = 0; i < side.rows.size(); ++i) {
                const UiRect& r = side.rows[i];
                CHECK(r.y >= side.roster.y);
                CHECK(r.y + r.h <= side.roster.y + side.roster.h);
                CHECK(r.h >= 28.0f * s);
                if (i > 0) {
                    CHECK_FALSE(overlap(r, side.rows[i - 1]));
                }
            }
        }
    }
}
} // TEST_SUITE("game/online-pages")
