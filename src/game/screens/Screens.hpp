// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's screens, made through these functions so that App needs none of their headers.
#pragma once

#include "game/app/Screen.hpp"

#include <memory>

namespace kr::game {

class App;

[[nodiscard]] std::unique_ptr<Screen> makePracticeScreen(App& app);

} // namespace kr::game
