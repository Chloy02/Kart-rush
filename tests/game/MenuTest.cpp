// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A menu page's model (M6 D24): the focus wraps and skips disabled items, Left and Right cycle choices, Select and Back
// report themselves. And the controls page's key names (D20).
#include "game/ui/Menu.hpp"

#include "game/ui/KeyNames.hpp"

#include <doctest/doctest.h>

using kr::game::keyName;
using kr::game::Menu;
using kr::game::MenuItem;
using kr::game::MenuNav;
using kr::game::MenuOutcome;
using kr::game::navigate;

namespace {

// A, B (disabled), C with three choices, D.
Menu sample()
{
    Menu m;
    m.title = "SAMPLE";
    m.items = {{"A", {}, 0, true}, {"B", {}, 0, false}, {"C", {"x", "y", "z"}, 0, true}, {"D", {}, 0, true}};
    return m;
}

} // namespace

TEST_SUITE("game/menu") {
TEST_CASE("Down and Up move the focus, skip disabled items and wrap at both ends")
{
    Menu m = sample();
    CHECK(navigate(m, MenuNav::Down) == MenuOutcome::Moved);
    CHECK(m.focus == 2); // B is disabled
    CHECK(navigate(m, MenuNav::Down) == MenuOutcome::Moved);
    CHECK(m.focus == 3);
    CHECK(navigate(m, MenuNav::Down) == MenuOutcome::Moved);
    CHECK(m.focus == 0); // wrapped
    CHECK(navigate(m, MenuNav::Up) == MenuOutcome::Moved);
    CHECK(m.focus == 3); // wrapped back
    CHECK(navigate(m, MenuNav::Up) == MenuOutcome::Moved);
    CHECK(navigate(m, MenuNav::Up) == MenuOutcome::Moved);
    CHECK(m.focus == 0);
}

TEST_CASE("Left and Right cycle the focused item's choices, wrapping; a plain item has none to cycle")
{
    Menu m = sample();
    CHECK(navigate(m, MenuNav::Right) == MenuOutcome::None); // A is plain
    m.focus = 2;
    CHECK(navigate(m, MenuNav::Right) == MenuOutcome::Changed);
    CHECK(m.items[2].choice == 1);
    CHECK(navigate(m, MenuNav::Right) == MenuOutcome::Changed);
    CHECK(navigate(m, MenuNav::Right) == MenuOutcome::Changed);
    CHECK(m.items[2].choice == 0); // wrapped
    CHECK(navigate(m, MenuNav::Left) == MenuOutcome::Changed);
    CHECK(m.items[2].choice == 2); // wrapped back
}

TEST_CASE("Select reports the focused item, Back reports itself, None does nothing")
{
    Menu m = sample();
    m.focus = 3;
    CHECK(navigate(m, MenuNav::Select) == MenuOutcome::Selected);
    CHECK(navigate(m, MenuNav::Back) == MenuOutcome::Back);
    CHECK(navigate(m, MenuNav::None) == MenuOutcome::None);
    CHECK(m.focus == 3);
}

TEST_CASE("a page with one enabled item never moves, and an empty page only goes back")
{
    Menu one;
    one.items = {{"Off", {}, 0, false}, {"Back", {}, 0, true}};
    one.focus = 1;
    CHECK(navigate(one, MenuNav::Down) == MenuOutcome::None);
    CHECK(navigate(one, MenuNav::Up) == MenuOutcome::None);
    CHECK(one.focus == 1);
    Menu empty;
    for (const MenuNav nav : {MenuNav::Up, MenuNav::Down, MenuNav::Left, MenuNav::Right, MenuNav::Select}) {
        CHECK(navigate(empty, nav) == MenuOutcome::None);
    }
    CHECK(navigate(empty, MenuNav::Back) == MenuOutcome::Back);
}

TEST_CASE("key names: letters, digits, arrows, Space and Escape have one; F11 and unknown codes have none")
{
    // raylib's key codes, written out because tests may not include raylib (rule P6).
    CHECK(keyName(65) == "A");
    CHECK(keyName(90) == "Z");
    CHECK(keyName(48) == "0");
    CHECK(keyName(57) == "9");
    CHECK(keyName(265) == "Up");
    CHECK(keyName(263) == "Left");
    CHECK(keyName(32) == "Space");
    CHECK(keyName(257) == "Enter");
    CHECK(keyName(340) == "Left Shift");
    CHECK(keyName(256) == "Esc");
    CHECK(keyName(300).empty()); // F11
    CHECK(keyName(0).empty());
    CHECK(keyName(-5).empty());
}
} // TEST_SUITE("game/menu")
