// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A menu page (M6 D24) as a pure model: a title and items, some with choices that Left and Right cycle. Driven by the
// keyboard (arrows, Enter, Escape) and the pad (stick or d-pad, A, B), so tests drive it without a window. drawMenu,
// in Menu.cpp, is the only part that uses raylib (rule P6).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace kr::game {

enum class MenuNav : uint8_t { None, Up, Down, Left, Right, Select, Back };

struct MenuItem {
    std::string label;
    std::vector<std::string> choices; // empty: a plain item, which Select activates
    int choice = 0;                   // the index into choices
    bool enabled = true;
};

struct Menu {
    std::string title;
    std::vector<MenuItem> items;
    int focus = 0; // the index into items
};

// None: nothing happened. Moved: the focus changed. Changed: the focused item's choice changed. Selected: Select on the
// focused item. Back: Back.
enum class MenuOutcome : uint8_t { None, Moved, Changed, Selected, Back };

// Up and Down move the focus, wrapping and skipping disabled items; Left and Right cycle the focused item's choices,
// wrapping.
[[nodiscard]] MenuOutcome navigate(Menu& m, MenuNav nav);
// Draws the page centred on a screen of that size, with the HUD's font, the focused item highlighted.
void drawMenu(const Menu& m, int screenWidth, int screenHeight);

} // namespace kr::game
