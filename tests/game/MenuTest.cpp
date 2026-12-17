// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A menu page's model (M6 D24): the focus wraps and skips disabled items, Left and Right cycle choices, Select and Back
// report themselves. And the controls page's key names (D20). v1.1: the layout that both draws and hit-tests, on every
// real page at 720p, 1080p and 2160p, the mouse (hover only when it moved, a click on release) and the focus easing.
#include "game/ui/Menu.hpp"

#include "game/save/Profile.hpp"
#include "game/save/Settings.hpp"
#include "game/ui/KeyNames.hpp"
#include "game/ui/MenuFlow.hpp"

#include <cstddef>
#include <doctest/doctest.h>
#include <utility>

using kr::game::keyName;
using kr::game::Menu;
using kr::game::MenuItem;
using kr::game::MenuNav;
using kr::game::MenuOutcome;
using kr::game::navigate;
using kr::game::UiRect;

namespace {

// A, B (disabled), C with three choices, D.
Menu sample()
{
    Menu m;
    m.title = "SAMPLE";
    m.items = {{"A", {}, 0, true}, {"B", {}, 0, false}, {"C", {"x", "y", "z"}, 0, true}, {"D", {}, 0, true}};
    return m;
}

bool inside(const UiRect& r, int w, int h)
{
    return r.x >= 0.0f && r.y >= 0.0f && r.x + r.w <= static_cast<float>(w) && r.y + r.h <= static_cast<float>(h);
}

bool overlap(const UiRect& a, const UiRect& b)
{
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

bool contains(const UiRect& outer, const UiRect& r)
{
    return r.x >= outer.x && r.y >= outer.y && r.x + r.w <= outer.x + outer.w && r.y + r.h <= outer.y + outer.h;
}

std::pair<float, float> centre(const UiRect& r)
{
    return {r.x + r.w / 2.0f, r.y + r.h / 2.0f};
}

// Down from an item to the press and the release on the same spot.
MenuOutcome click(Menu& m, const kr::game::MenuLayout& l, kr::game::PointerState& s, float x, float y)
{
    CHECK(kr::game::point(m, l, {x, y, false, true}, s) != MenuOutcome::Selected); // a press alone never acts
    return kr::game::point(m, l, {x, y, false, false}, s);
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

TEST_CASE("layoutMenu's item rectangles lie inside the screen, don't overlap, and hold >= 26 px text at 720p, 1080p "
          "and 2160p")
{
    const kr::game::MenuFlow flow(kr::game::Settings{}, kr::game::Profile{});
    const std::pair<int, int> sizes[] = {{1280, 720}, {1920, 1080}, {3840, 2160}};
    for (int p = 0; p < static_cast<int>(kr::game::MenuPage::Count); ++p) {
        const Menu& m = flow.menu(static_cast<kr::game::MenuPage>(p));
        for (const auto& [w, h] : sizes) {
            CAPTURE(p);
            CAPTURE(w);
            const float s = kr::game::menuScale(w, h);
            CHECK(s == doctest::Approx(static_cast<float>(h) / 1080.0f));
            const kr::game::MenuLayout l = kr::game::layoutMenu(m, w, h, s);
            REQUIRE(l.items.size() == m.items.size());
            REQUIRE(l.values.size() == m.items.size());
            // Every text at least 26 px at 1080p, scaled by the height.
            for (const float px : {l.titlePx, l.itemPx, l.primaryPx, l.smallPx}) {
                CHECK(px >= 26.0f * s - 0.01f);
            }
            for (const UiRect& chrome : {l.profileChip, l.promptBar, l.title, l.panel}) {
                CHECK(inside(chrome, w, h));
            }
            CHECK_FALSE(overlap(l.profileChip, l.title));
            for (size_t i = 0; i < l.items.size(); ++i) {
                CAPTURE(i);
                const UiRect& r = l.items[i];
                CHECK(inside(r, w, h));
                CHECK(r.h >= (m.items[i].enabled ? l.itemPx : l.smallPx));
                CHECK(r.h >= 48.0f * s - 0.01f); // a target a finger or a mouse hits
                CHECK_FALSE(overlap(r, l.promptBar));
                CHECK_FALSE(overlap(r, l.profileChip));
                CHECK_FALSE(overlap(r, l.title));
                CHECK(contains(l.panel, r));
                for (size_t j = i + 1; j < l.items.size(); ++j) {
                    CHECK_FALSE(overlap(r, l.items[j]));
                }
                if (m.items[i].choices.empty() || m.items[i].style == kr::game::ItemStyle::Cards) {
                    CHECK(l.values[i].w == 0.0f);
                } else {
                    CHECK(contains(r, l.values[i]));
                }
            }
            const bool cards = !m.items.empty() && m.items[0].style == kr::game::ItemStyle::Cards;
            REQUIRE(l.cards.size() == (cards ? m.items[0].choices.size() : 0));
            for (size_t c = 0; c < l.cards.size(); ++c) {
                CHECK(contains(l.items[0], l.cards[c]));
                for (size_t d = c + 1; d < l.cards.size(); ++d) {
                    CHECK_FALSE(overlap(l.cards[c], l.cards[d]));
                }
            }
        }
    }
}

TEST_CASE("a point inside item k's rectangle hit-tests to k, and one outside every item to -1")
{
    const kr::game::MenuFlow flow(kr::game::Settings{}, kr::game::Profile{});
    const kr::game::MenuLayout l = kr::game::layoutMenu(flow.menu(), 1280, 720, kr::game::menuScale(1280, 720));
    for (size_t k = 0; k < l.items.size(); ++k) {
        const UiRect& r = l.items[k];
        const auto [x, y] = centre(r);
        CHECK(kr::game::hitItem(l, x, y) == static_cast<int>(k));
        CHECK(kr::game::hitItem(l, r.x + 1.0f, r.y + 1.0f) == static_cast<int>(k));
        CHECK(kr::game::hitItem(l, r.x + r.w - 1.0f, r.y + r.h - 1.0f) == static_cast<int>(k));
    }
    CHECK(kr::game::hitItem(l, 1279.0f, 360.0f) == -1); // the scene, right of the column
}

TEST_CASE("hover moves focus only when the mouse moved since the last frame")
{
    Menu m = sample();
    const kr::game::MenuLayout l = kr::game::layoutMenu(m, 1920, 1080, 1.0f);
    kr::game::PointerState s;
    const auto [x, y] = centre(l.items[3]);
    CHECK(kr::game::point(m, l, {x, y, false, false}, s) == MenuOutcome::None); // resting there: the keys keep it
    CHECK(m.focus == 0);
    CHECK(kr::game::point(m, l, {x, y, true, false}, s) == MenuOutcome::Moved);
    CHECK(m.focus == 3);
    CHECK(navigate(m, MenuNav::Up) == MenuOutcome::Moved); // the keyboard takes it back
    CHECK(kr::game::point(m, l, {x, y, false, false}, s) == MenuOutcome::None);
    CHECK(m.focus == 2);
    const auto [bx, by] = centre(l.items[1]); // B is disabled: hovering it moves nothing
    CHECK(kr::game::point(m, l, {bx, by, true, false}, s) == MenuOutcome::None);
    CHECK(m.focus == 2);
}

TEST_CASE("a click on an item selects it on release; released elsewhere, nothing; on a value, its arrows change it")
{
    Menu m = sample();
    const kr::game::MenuLayout l = kr::game::layoutMenu(m, 1920, 1080, 1.0f);
    kr::game::PointerState s;
    const auto [dx, dy] = centre(l.items[3]);
    CHECK(click(m, l, s, dx, dy) == MenuOutcome::Selected);
    CHECK(m.focus == 3);

    const auto [ax, ay] = centre(l.items[0]); // pressed on A, released on D: cancelled
    CHECK(kr::game::point(m, l, {ax, ay, false, true}, s) == MenuOutcome::None);
    CHECK(kr::game::point(m, l, {dx, dy, false, false}, s) == MenuOutcome::None);

    const UiRect& value = l.values[2]; // C's choices: the value's left half goes back, its right half on
    CHECK(click(m, l, s, value.x + value.w * 0.9f, value.y + value.h / 2.0f) == MenuOutcome::Changed);
    CHECK(m.items[2].choice == 1);
    CHECK(click(m, l, s, value.x + value.w * 0.1f, value.y + value.h / 2.0f) == MenuOutcome::Changed);
    CHECK(click(m, l, s, value.x + value.w * 0.1f, value.y + value.h / 2.0f) == MenuOutcome::Changed);
    CHECK(m.items[2].choice == 2);
    CHECK(m.focus == 2);
    const UiRect& row = l.items[2]; // off the value, on the label: Select (the controls' rows arm a binding there)
    CHECK(click(m, l, s, row.x + 20.0f, row.y + row.h / 2.0f) == MenuOutcome::Selected);
    CHECK(m.items[2].choice == 2);
}

TEST_CASE("a click on an arena card picks that arena")
{
    Menu m;
    m.items = {{"Arena", {"One", "Two", "Three"}, 0, true, kr::game::ItemStyle::Cards}, {"Back", {}, 0, true}};
    m.focus = 1;
    const kr::game::MenuLayout l = kr::game::layoutMenu(m, 1920, 1080, 1.0f);
    REQUIRE(l.cards.size() == 3);
    kr::game::PointerState s;
    const auto [x, y] = centre(l.cards[2]);
    CHECK(click(m, l, s, x, y) == MenuOutcome::Changed);
    CHECK(m.items[0].choice == 2);
    CHECK(m.focus == 0);
    CHECK(click(m, l, s, x, y) == MenuOutcome::None); // already that arena
}

TEST_CASE("the focus eases in within about 100 ms, the page's entrance runs on, and neither waits on input")
{
    Menu m = sample();
    kr::game::MenuMotion motion;
    for (int i = 0; i < 9; ++i) { // 150 ms at 60 Hz
        kr::game::stepMotion(motion, m, 1.0f / 60.0f);
    }
    REQUIRE(motion.focus.size() == m.items.size());
    CHECK(motion.focus[0] > 0.9f);
    CHECK(motion.focus[3] < 0.1f);
    CHECK(motion.seconds == doctest::Approx(0.15f));
    CHECK(navigate(m, MenuNav::Down) == MenuOutcome::Moved); // the page answers mid-entrance
    kr::game::stepMotion(motion, m, 1.0f / 60.0f);
    CHECK(motion.focus[2] > 0.0f);
    CHECK(motion.focus[0] < 1.0f);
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
