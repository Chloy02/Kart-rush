// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Practice (spec §3): you and the scripted karts in a local match. Until Task 1b, a placeholder frame: the sky,
// raylib's ground plane and the game's name.
#pragma once

#include "game/app/Screen.hpp"

namespace kr::game {

class PracticeScreen final : public Screen {
  public:
    [[nodiscard]] const char* name() const override { return "practice"; }
    void update(float /*dtSeconds*/) override {}
    void draw() override;
};

} // namespace kr::game
