// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Placeholder until Task 7: raylib's default font straight on the scene, with no panels.
#include "game/ui/Hud.hpp"

#include <raylib.h>
#include <string>

namespace kr::game {

namespace {

constexpr int kText = 20, kTitle = 40, kMargin = 16;
constexpr Color kInk{24, 32, 48, 255};

void centred(const char* text, int screenWidth, int y, int size)
{
    DrawText(text, (screenWidth - MeasureText(text, size)) / 2, y, size, kInk);
}

} // namespace

void drawHud(const HudModel& m, int screenWidth, int screenHeight)
{
    const std::string fps = std::to_string(m.fps) + " FPS";
    DrawText(fps.c_str(), screenWidth - MeasureText(fps.c_str(), kText) - kMargin, kMargin, kText, kInk);
    if (!m.synced) {
        centred("Joining the local match...", screenWidth, (screenHeight - kText) / 2, kText);
    }
    if (m.paused) {
        centred("PAUSED", screenWidth, screenHeight / 2 - kTitle - kMargin, kTitle);
        centred("Esc - resume    Q - quit", screenWidth, screenHeight / 2 + kMargin, kText);
    }
}

} // namespace kr::game
