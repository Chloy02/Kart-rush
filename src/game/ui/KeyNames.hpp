// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The controls page's key labels (M6 D20): the raylib key codes a player can bind, by name. A code without a name
// cannot be bound, so the page never shows a key it cannot name.
#pragma once

#include "game/save/Settings.hpp" // KeyCode

#include <string_view>

namespace kr::game {

// "A" to "Z", "0" to "9", "Up", "Down", "Left", "Right", "Space", "Enter", "Tab", "Backspace", "Left Shift",
// "Right Shift", "Left Ctrl", "Right Ctrl", "Left Alt", "Right Alt", and "Esc" (Pause's default); "" for any other
// code.
[[nodiscard]] std::string_view keyName(KeyCode k);

} // namespace kr::game
