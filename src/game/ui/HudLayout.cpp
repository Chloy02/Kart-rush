// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/ui/HudLayout.hpp"

#include <algorithm>
#include <string>

namespace kr::game {

namespace {

// Logical widths for the longest text at kHudTextSize (raylib's default font, DrawText's spacing): the title is 328, a
// status line at 3 digits each is 174, the join message 244, and the pause overlay's longest line (16 units) is 878.
constexpr float kTitleW = 380.0f, kStatusW = 220.0f, kJoinW = 320.0f, kPanelH = 40.0f, kPauseW = 1000.0f;
constexpr float kPausePad = 24.0f, kLineSpacing = 1.5f; // a line's row is 1.5 x its text size

constexpr float rowHeight(size_t i)
{
    return kPauseLines[i].size * kLineSpacing;
}

constexpr float pauseHeight()
{
    float h = 2.0f * kPausePad;
    for (size_t i = 0; i < kPauseLines.size(); ++i) {
        h += rowHeight(i);
    }
    return h;
}

} // namespace

float uiScale(int screenW, int screenH)
{
    return std::min(static_cast<float>(screenW) / kUiWidth, static_cast<float>(screenH) / kUiHeight);
}

UiRect anchored(float ax, float ay, float dx, float dy, float w, float h, int screenW, int screenH)
{
    const float s = uiScale(screenW, screenH);
    return {static_cast<float>(screenW) * ax + s * dx - s * w * ax,
            static_cast<float>(screenH) * ay + s * dy - s * h * ay, s * w, s * h};
}

UiRect hudPanel(HudPanel p, int screenW, int screenH)
{
    return p == HudPanel::Title ? anchored(0, 0, kUiMargin, kUiMargin, kTitleW, kPanelH, screenW, screenH)
                                : anchored(1, 0, -kUiMargin, kUiMargin, kStatusW, kPanelH, screenW, screenH);
}

UiRect joinPanel(int screenW, int screenH)
{
    return anchored(0.5f, 0.5f, 0, 0, kJoinW, kPanelH, screenW, screenH);
}

UiRect pausePanel(int screenW, int screenH)
{
    return anchored(0.5f, 0.5f, 0, 0, kPauseW, pauseHeight(), screenW, screenH);
}

UiRect pauseLine(size_t i, int screenW, int screenH)
{
    UiRect row = pausePanel(screenW, screenH);
    const float s = uiScale(screenW, screenH);
    float above = kPausePad;
    for (size_t j = 0; j < i; ++j) {
        above += rowHeight(j);
    }
    row.y += s * above;
    row.h = s * rowHeight(i);
    return row;
}

std::string formatFps(int fps)
{
    return std::to_string(fps) + " FPS";
}

std::string formatPing(int ms)
{
    return ms < 0 ? "-- ms" : std::to_string(ms) + " ms";
}

std::string statusText(int fps, int pingMs)
{
    return formatFps(fps) + " · " + formatPing(pingMs);
}

} // namespace kr::game
