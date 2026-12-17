// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// v1.2: the match's menus (PracticeScreen's pause, Controls and results pages) as pure models, driven as the screen
// drives them: navigate for the keys and the pad, point for the mouse, matchMenuAct for what an outcome does.
#include "game/screens/PracticeScreen.hpp"
#include "game/ui/Menu.hpp"

#include <doctest/doctest.h>

using kr::game::MatchMenu;
using kr::game::matchMenu;
using kr::game::MatchMenuAct;
using kr::game::matchMenuAct;
using kr::game::Menu;
using kr::game::MenuNav;

namespace {

MatchMenuAct press(MatchMenu page, Menu& m, MenuNav nav)
{
    return matchMenuAct(page, m, kr::game::navigate(m, nav));
}

// A click (down, then up) in the middle of item i.
MatchMenuAct click(MatchMenu page, Menu& m, int i)
{
    const kr::game::MenuLayout l = kr::game::layoutMenu(m, 1280, 720, kr::game::menuScale(1280, 720));
    const kr::game::UiRect& r = l.items[static_cast<size_t>(i)];
    kr::game::PointerState state;
    const float x = r.x + r.w / 2.0f, y = r.y + r.h / 2.0f;
    (void)kr::game::point(m, l, {x, y, true, true}, state);
    return matchMenuAct(page, m, kr::game::point(m, l, {x, y, false, false}, state));
}

} // namespace

TEST_SUITE("game/match-menu") {
TEST_CASE("the pause menu: Resume first and focused, Controls, and Quit to title or Quit")
{
    const Menu m = matchMenu(MatchMenu::Pause, false, true);
    CHECK(m.title == "PAUSED");
    REQUIRE(m.items.size() == 3);
    CHECK(m.focus == 0);
    CHECK(m.items[0].label == "Resume");
    CHECK(m.items[0].style == kr::game::ItemStyle::Primary);
    CHECK(m.items[1].label == "Controls");
    CHECK(m.items[2].label == "Quit to title");
    CHECK(matchMenu(MatchMenu::Pause, false, false).items[2].label == "Quit");
}

TEST_CASE("the pause menu with the keys and the pad: Select acts on the focus, Back resumes")
{
    Menu m = matchMenu(MatchMenu::Pause, false, true);
    CHECK(press(MatchMenu::Pause, m, MenuNav::Select) == MatchMenuAct::Resume);
    CHECK(press(MatchMenu::Pause, m, MenuNav::Down) == MatchMenuAct::None);
    CHECK(press(MatchMenu::Pause, m, MenuNav::Select) == MatchMenuAct::OpenControls);
    CHECK(press(MatchMenu::Pause, m, MenuNav::Down) == MatchMenuAct::None);
    CHECK(press(MatchMenu::Pause, m, MenuNav::Select) == MatchMenuAct::Quit);
    CHECK(press(MatchMenu::Pause, m, MenuNav::Down) == MatchMenuAct::None); // wraps to Resume
    CHECK(m.focus == 0);
    CHECK(press(MatchMenu::Pause, m, MenuNav::Back) == MatchMenuAct::Resume);
    CHECK(press(MatchMenu::Pause, m, MenuNav::Left) == MatchMenuAct::None);
}

TEST_CASE("the Controls page: Back, by Select or by Back, returns to the pause menu")
{
    Menu m = matchMenu(MatchMenu::Controls, false, true);
    CHECK(m.title == "CONTROLS");
    CHECK(press(MatchMenu::Controls, m, MenuNav::Select) == MatchMenuAct::CloseControls);
    CHECK(press(MatchMenu::Controls, m, MenuNav::Back) == MatchMenuAct::CloseControls);
}

TEST_CASE("the pause menu with the mouse: a click acts on the item under it")
{
    for (int i = 0; i < 3; ++i) {
        CAPTURE(i);
        Menu m = matchMenu(MatchMenu::Pause, false, true);
        constexpr MatchMenuAct kActs[]{MatchMenuAct::Resume, MatchMenuAct::OpenControls, MatchMenuAct::Quit};
        CHECK(click(MatchMenu::Pause, m, i) == kActs[i]);
        CHECK(m.focus == i);
    }
}

TEST_CASE("the results menu: Play again (focused) and Back to title; online, no play again; Back does nothing")
{
    Menu m = matchMenu(MatchMenu::Results, false, true);
    CHECK(m.title == "RESULTS");
    REQUIRE(m.items.size() == 2);
    CHECK(m.items[0].label == "Play again");
    CHECK(m.items[1].label == "Back to title");
    CHECK(press(MatchMenu::Results, m, MenuNav::Back) == MatchMenuAct::None);
    CHECK(press(MatchMenu::Results, m, MenuNav::Select) == MatchMenuAct::PlayAgain);
    CHECK(press(MatchMenu::Results, m, MenuNav::Down) == MatchMenuAct::None);
    CHECK(press(MatchMenu::Results, m, MenuNav::Select) == MatchMenuAct::Quit);
    Menu clicked = matchMenu(MatchMenu::Results, false, false);
    CHECK(clicked.items[1].label == "Quit");
    CHECK(click(MatchMenu::Results, clicked, 0) == MatchMenuAct::PlayAgain);
    CHECK(click(MatchMenu::Results, clicked, 1) == MatchMenuAct::Quit);

    Menu online = matchMenu(MatchMenu::Results, true, true);
    REQUIRE(online.items.size() == 1);
    CHECK(press(MatchMenu::Results, online, MenuNav::Select) == MatchMenuAct::Quit);
}
} // TEST_SUITE("game/match-menu")
