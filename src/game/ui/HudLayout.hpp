// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Where the HUD's panels sit and what they say, in plain numbers and strings: no raylib, so tests run anywhere (rule
// P6). The layout is HillRush's: a logical 1280 x 720 screen scaled by min(w / 1280, h / 720). Panel sizes are fixed
// logical widths, not measured text: without a window raylib's MeasureText returns 0, so a measured layout would pass
// its tests without checking anything. The widths leave room for the longest text (see Hud.cpp, which centres the text
// in each panel with MeasureText).
#pragma once

#include "game/render/MeshData.hpp" // Rgba8

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace kr::game {

struct UiRect {
    float x, y, w, h; // screen pixels
};

inline constexpr float kUiWidth = 1280.0f, kUiHeight = 720.0f; // the logical screen
inline constexpr float kUiMargin = 16.0f;                      // logical units

// Logical units to pixels.
[[nodiscard]] float uiScale(int screenW, int screenH);

// A w x h rectangle (logical units) on the real screen: anchor ax, ay in {0, 0.5, 1} picks the screen point and the
// rectangle's own matching point, and dx, dy (logical units) move it. So (1, 0, -16, 16) is the top-right corner with
// the margin, and extra width on a wide screen lands between the left and right anchors.
[[nodiscard]] UiRect anchored(float ax, float ay, float dx, float dy, float w, float h, int screenW, int screenH);

// Every HUD element sits on an opaque panel, so a panel's pixels depend on the HUD alone, never on the scene or the
// render scale.
inline constexpr Rgba8 kHudPanelColor{24, 20, 40, 255};

enum class HudPanel : uint8_t { Title, Status, Count };
[[nodiscard]] UiRect hudPanel(HudPanel p, int screenW, int screenH); // Title: top left; Status: top right
[[nodiscard]] UiRect joinPanel(int screenW, int screenH);            // the middle, until synced
[[nodiscard]] UiRect pausePanel(int screenW, int screenH);           // the middle, over everything

// Text sizes are logical units (the panels' text and the pause overlay's lines).
inline constexpr float kHudTextSize = 20.0f;
inline constexpr const char* kHudTitle = "PRACTICE · PROVING GROUNDS"; // U+00B7: in raylib's default font
inline constexpr const char* kHudJoining = "Joining the local match...";

struct PauseLine {
    const char* text;
    float size;
};
// Fire is not listed: M2 has none (D3).
inline constexpr std::array<PauseLine, 5> kPauseLines{{
    {"PAUSED", 40.0f},
    {"Esc - resume", 20.0f},
    {"Q - quit", 20.0f},
    {"W / Up throttle · S / Down brake, then reverse · A D / Left Right steer · F11 fullscreen "
     "· F12 screenshot",
     16.0f},
    {"Gamepad: left stick steer · RT throttle · LT brake, reverse · Start pause", 16.0f},
}};
// Line i's row: the pause panel's full width, and the line's own height.
[[nodiscard]] UiRect pauseLine(size_t i, int screenW, int screenH);

[[nodiscard]] std::string formatFps(int fps);              // "60 FPS"
[[nodiscard]] std::string formatPing(int ms);              // "12 ms"; "-- ms" while there is no RTT sample (ms < 0)
[[nodiscard]] std::string statusText(int fps, int pingMs); // "60 FPS · 12 ms"

} // namespace kr::game
