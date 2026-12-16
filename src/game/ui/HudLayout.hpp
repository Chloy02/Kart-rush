// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Where the HUD's panels sit and what they say, in plain numbers and strings: no raylib, so tests run anywhere (rule
// P6). The layout is HillRush's: a logical 1280 x 720 screen scaled by min(w / 1280, h / 720). Panel sizes are fixed
// logical widths, not measured text: without a window raylib's MeasureText returns 0, so a measured layout would pass
// its tests without checking anything. The widths leave room for the longest text (see Hud.cpp, which centres the text
// in each panel with MeasureText).
#pragma once

#include "game/app/ChaseCamera.hpp" // CameraView
#include "game/render/MeshData.hpp" // Rgba8
#include "sim/match/Standings.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/Arenas.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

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

// Title is M2's (top left); the rest of the corners and edges are M3's match HUD, where the Leaderboard takes the
// Title's place. Status (top right) is the same rectangle in both, so its exactness check across render scales holds.
// Vitals: HP and timer, top centre; Banner: under it; KillFeed: under Status; Weapon: bottom right; Wrecked: the
// middle while you are wrecked; Results: the standings, over everything after the match.
enum class HudPanel : uint8_t { Title, Status, Leaderboard, Vitals, Banner, KillFeed, Weapon, Wrecked, Results, Count };
[[nodiscard]] UiRect hudPanel(HudPanel p, int screenW, int screenH);
[[nodiscard]] UiRect joinPanel(int screenW, int screenH);  // the middle, until synced
[[nodiscard]] UiRect pausePanel(int screenW, int screenH); // the middle, over everything

// Text sizes are logical units (the panels' text and the pause overlay's lines).
inline constexpr float kHudTextSize = 20.0f;
inline constexpr const char* kHudJoining = "Joining the local match...";

struct PauseLine {
    const char* text;
    float size;
};
inline constexpr std::array<PauseLine, 6> kPauseLines{{
    {"PAUSED", 40.0f},
    {"Esc - resume", 20.0f},
    {"Q - quit", 20.0f},
    {"W / Up throttle · S / Down brake, then reverse · A D / Left Right steer · F11 fullscreen "
     "· F12 screenshot",
     16.0f},
    {"Gamepad: left stick steer · RT throttle · LT brake, reverse · Start pause", 16.0f},
    {"Space / pad A, RB fire", 16.0f}, // M3 (D24)
}};
// Line i's row: the pause panel's full width, and the line's own height.
[[nodiscard]] UiRect pauseLine(size_t i, int screenW, int screenH);

[[nodiscard]] std::string formatFps(int fps);              // "60 FPS"
[[nodiscard]] std::string formatPing(int ms);              // "12 ms"; "-- ms" while there is no RTT sample (ms < 0)
[[nodiscard]] std::string statusText(int fps, int pingMs); // "60 FPS · 12 ms"
// The title panel's text with combat off: "PRACTICE · PROVING GROUNDS" (M2's; U+00B7 is in raylib's default font), or
// the arena's own title (M6).
[[nodiscard]] std::string hudTitle(sim::ArenaId arena);

// ---- M3's match HUD ----------------------------------------------------------------------------------------------

// The codepoints initHud loads from the HUD font (D19): printable ASCII and U+00B7, the "·" in the HUD's texts. Not
// '|', which no HUD text uses: Lilita One's is taller than the 64 px atlas, and raylib warns of it on every run.
[[nodiscard]] constexpr bool inHudFont(uint32_t cp)
{
    return ((cp >= 0x20u && cp <= 0x7Eu) && cp != 0x7Cu) || cp == 0xB7u;
}

// A w x h rectangle (logical units) at dx, dy (logical units) from outer's top-left corner, at the given uiScale.
[[nodiscard]] UiRect within(const UiRect& outer, float dx, float dy, float w, float h, float scale);

inline constexpr size_t kLeaderRows = 4;               // the top 3, and you under them when you are lower
inline constexpr size_t kFeedLines = 5;                // the kill feed's, newest last
inline constexpr size_t kResultsRows = sim::kMaxKarts; // one per seat
// Line 0 is "#2 / 8"; lines 1 to kLeaderRows are the rows.
[[nodiscard]] UiRect leaderboardLine(size_t i, int screenW, int screenH);
[[nodiscard]] UiRect killFeedLine(size_t i, int screenW, int screenH);
// Line 0: "WRECKED BY KART 3"; line 1: "Respawning in 2".
[[nodiscard]] UiRect wreckedLine(size_t i, int screenW, int screenH);
// Line 0: the title; 1: the column heads; 2 to 1 + kResultsRows: the standings; then the footer.
[[nodiscard]] UiRect resultsLine(size_t i, int screenW, int screenH);
[[nodiscard]] UiRect hpBar(int screenW, int screenH);    // the full-health bar, in Vitals; the number sits on it
[[nodiscard]] UiRect timerBox(int screenW, int screenH); // the timer, in Vitals right of the bar

inline constexpr const char* kResultsTitle = "RESULTS";
inline constexpr const char* kResultsFooter = "Enter - play again · Q - quit";
inline constexpr std::array<const char*, 4> kResultsColumns{"#", "KART", "SCORE", "DEATHS"};

// "m:ss" of the ticks left (matchTicks - tick), rounded up to the whole second: 10,800 is "3:00", 59 is "0:01".
[[nodiscard]] std::string formatTimer(uint32_t ticksLeft);
// The leaderboard's rows from the standings (best first): the top 3, and your row under them when you are lower.
[[nodiscard]] std::vector<sim::StandingRow> leaderboardRows(std::span<const sim::StandingRow> standings,
                                                            uint8_t ownSeat);
// "#2 / 8": your rank among the rows; "" when your seat has no row.
[[nodiscard]] std::string rankText(std::span<const sim::StandingRow> standings, uint8_t ownSeat);
// The weapon panel: "TRI-ROCKETS · 3", the ammo left; the Spike Ring's "SPIKE RING" until pressed, then "SPIKE RING ·
// 6s", the seconds left while it is active, and Overdrive's the same way (M6). The Sentry's is "SENTRY". "" for no
// weapon (no panel).
[[nodiscard]] std::string weaponText(sim::WeaponKind kind, int ammo, int cooldownTicks);
// M6: the Boomer's charge while fire is held, a thin bar along the weapon panel's bottom, under its text, filled by
// chargeFraction: the ticks held over the Boomer's fullChargeTicks, at most 1.
[[nodiscard]] UiRect chargeBar(int screenW, int screenH);
[[nodiscard]] float chargeFraction(uint32_t ticksHeld);
// "WRECKED BY KART 3" (seatName), or "WRECKED" with no credited killer (a void death).
[[nodiscard]] std::string wreckedText(std::optional<uint8_t> killer, uint8_t ownSeat);
[[nodiscard]] std::string respawnText(uint32_t respawnTicks); // "Respawning in 2", rounded up

// Name tags and health bars over karts: a 40 x 5 bar (logical units) centred on the projection of the kart's position
// plus kTagLiftM, with the name above it.
inline constexpr float kTagLiftM = 1.6f;
struct ScreenPoint {
    float x, y; // screen pixels
};
// The point's place on a w x h screen through the view (raylib's perspective: fovyDegrees vertical, the screen's
// aspect), or nullopt when it is behind the camera or nearer than the near clip plane, or the view has no direction.
[[nodiscard]] std::optional<ScreenPoint> worldToScreen(const CameraView& view, core::Vec3 point, int screenW,
                                                       int screenH);
[[nodiscard]] UiRect tagBar(ScreenPoint at, int screenW, int screenH);
// The filled width of a fullWidth health bar: proportional to health, clamped to 0 to 100.
[[nodiscard]] float healthBarWidth(int health, float fullWidth);

} // namespace kr::game
