// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The HUD: every element on an opaque panel (HudLayout.hpp has the rectangles), in raylib's built-in font (D6).
#include "game/ui/Hud.hpp"

#include "game/ui/HudLayout.hpp"

#include <algorithm>
#include <cmath>
#include <raylib.h>

namespace kr::game {

namespace {

constexpr Color kPanel{kHudPanelColor.r, kHudPanelColor.g, kHudPanelColor.b, kHudPanelColor.a};
constexpr Color kInk{240, 240, 250, 255};

int whole(float v)
{
    return static_cast<int>(std::lround(v));
}

void fill(const UiRect& r)
{
    DrawRectangle(whole(r.x), whole(r.y), whole(r.w), whole(r.h), kPanel);
}

// The text centred in r. DrawText floors its size at 10 pixels (the default font's own), so below the window's 800 x
// 450 minimum the pause overlay's 16-unit lines come out wider than their panel.
void centred(const char* text, const UiRect& r, float logicalSize, float scale)
{
    const int size = std::max(whole(logicalSize * scale), 10);
    DrawText(text, whole(r.x + (r.w - static_cast<float>(MeasureText(text, size))) / 2.0f),
             whole(r.y + (r.h - static_cast<float>(size)) / 2.0f), size, kInk);
}

} // namespace

bool initHud()
{
    return true; // M3 Task 9 loads the font
}

void shutdownHud() {}

void drawHud(const HudModel& m, int screenWidth, int screenHeight)
{
    const float s = uiScale(screenWidth, screenHeight);
    const UiRect title = hudPanel(HudPanel::Title, screenWidth, screenHeight);
    const UiRect status = hudPanel(HudPanel::Status, screenWidth, screenHeight);
    fill(title);
    centred(kHudTitle, title, kHudTextSize, s);
    fill(status);
    centred(statusText(m.fps, m.pingMs).c_str(), status, kHudTextSize, s);
    if (!m.synced) {
        const UiRect join = joinPanel(screenWidth, screenHeight);
        fill(join);
        centred(kHudJoining, join, kHudTextSize, s);
    }
    if (m.paused) {
        fill(pausePanel(screenWidth, screenHeight));
        for (size_t i = 0; i < kPauseLines.size(); ++i) {
            centred(kPauseLines[i].text, pauseLine(i, screenWidth, screenHeight), kPauseLines[i].size, s);
        }
    }
}

} // namespace kr::game
