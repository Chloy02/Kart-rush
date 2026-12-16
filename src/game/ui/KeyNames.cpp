// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/ui/KeyNames.hpp"

#include <raylib.h>

namespace kr::game {

std::string_view keyName(KeyCode k)
{
    constexpr std::string_view kLetters = "ABCDEFGHIJKLMNOPQRSTUVWXYZ", kDigits = "0123456789";
    if (k >= KEY_A && k <= KEY_Z) {
        return kLetters.substr(static_cast<size_t>(k - KEY_A), 1);
    }
    if (k >= KEY_ZERO && k <= KEY_NINE) {
        return kDigits.substr(static_cast<size_t>(k - KEY_ZERO), 1);
    }
    switch (k) {
    case KEY_UP:
        return "Up";
    case KEY_DOWN:
        return "Down";
    case KEY_LEFT:
        return "Left";
    case KEY_RIGHT:
        return "Right";
    case KEY_SPACE:
        return "Space";
    case KEY_ENTER:
        return "Enter";
    case KEY_TAB:
        return "Tab";
    case KEY_BACKSPACE:
        return "Backspace";
    case KEY_LEFT_SHIFT:
        return "Left Shift";
    case KEY_RIGHT_SHIFT:
        return "Right Shift";
    case KEY_LEFT_CONTROL:
        return "Left Ctrl";
    case KEY_RIGHT_CONTROL:
        return "Right Ctrl";
    case KEY_LEFT_ALT:
        return "Left Alt";
    case KEY_RIGHT_ALT:
        return "Right Alt";
    case KEY_ESCAPE:
        return "Esc";
    default:
        return {};
    }
}

} // namespace kr::game
