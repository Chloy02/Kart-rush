// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/ui/HudLayout.hpp"

#include "game/app/SeatName.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace kr::game {

namespace {

// Logical widths for the longest text at kHudTextSize (raylib's default font, DrawText's spacing): the title is 328, a
// status line at 3 digits each is 174, the join message 244, and the pause overlay's longest line (16 units) is 878.
constexpr float kTitleW = 380.0f, kStatusW = 220.0f, kJoinW = 320.0f, kPanelH = 40.0f, kPauseW = 1000.0f;
constexpr float kPausePad = 24.0f, kLineSpacing = 1.5f; // a line's row is 1.5 x its text size

// M3's panels, for the HUD font at the sizes Hud.cpp draws: the leaderboard and the kill feed are kRowH rows (the
// leaderboard's under a kPanelH head line); the banner and the kill feed start under the top row.
constexpr float kRowH = 28.0f, kFeedStep = 32.0f, kBelowTop = kUiMargin + kPanelH + 8.0f;
constexpr float kBoardW = 300.0f, kVitalsW = 360.0f, kBannerW = 480.0f, kBannerH = 44.0f, kFeedW = 360.0f;
constexpr float kWeaponW = 320.0f, kWeaponH = 48.0f, kWreckedW = 480.0f, kWreckedH = 88.0f;
constexpr float kResultsW = 640.0f, kResultsPad = 16.0f, kResultsTitleH = 56.0f, kResultsFooterH = 40.0f;
constexpr float kTagBarW = 40.0f, kTagBarH = 5.0f;
constexpr float kPi = 3.14159265358979f;

constexpr float resultsHeight()
{
    return 2.0f * kResultsPad + kResultsTitleH + kRowH * static_cast<float>(1 + kResultsRows) + kResultsFooterH;
}

// Whole seconds, rounded up: 59 ticks is 1 s, so a timer reads 0:00 only once it has run out.
uint32_t secondsUp(uint32_t ticks)
{
    constexpr auto hz = static_cast<uint32_t>(sim::kTickHz);
    return ticks / hz + (ticks % hz != 0 ? 1u : 0u);
}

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
    const auto at = [screenW, screenH](float ax, float ay, float dx, float dy, float w, float h) {
        return anchored(ax, ay, dx, dy, w, h, screenW, screenH);
    };
    switch (p) {
    case HudPanel::Title:
        return at(0, 0, kUiMargin, kUiMargin, kTitleW, kPanelH);
    case HudPanel::Status:
    case HudPanel::Count:
        break;
    case HudPanel::Leaderboard:
        return at(0, 0, kUiMargin, kUiMargin, kBoardW, kPanelH + kRowH * static_cast<float>(kLeaderRows));
    case HudPanel::Vitals:
        return at(0.5f, 0, 0, kUiMargin, kVitalsW, kPanelH);
    case HudPanel::Banner:
        return at(0.5f, 0, 0, kBelowTop, kBannerW, kBannerH);
    case HudPanel::KillFeed:
        return at(1, 0, -kUiMargin, kBelowTop, kFeedW, kFeedStep * static_cast<float>(kFeedLines - 1) + kRowH);
    case HudPanel::Weapon:
        return at(1, 1, -kUiMargin, -kUiMargin, kWeaponW, kWeaponH);
    case HudPanel::Wrecked:
        return at(0.5f, 0.5f, 0, 0, kWreckedW, kWreckedH);
    case HudPanel::Results:
        return at(0.5f, 0.5f, 0, 0, kResultsW, resultsHeight());
    }
    return at(1, 0, -kUiMargin, kUiMargin, kStatusW, kPanelH); // Status: M2's, exactly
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

std::string hudTitle(sim::ArenaId arena)
{
    std::string title(sim::arenaTitle(arena));
    std::transform(title.begin(), title.end(), title.begin(),
                   [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; });
    return "PRACTICE · " + title;
}

UiRect within(const UiRect& outer, float dx, float dy, float w, float h, float scale)
{
    return {outer.x + scale * dx, outer.y + scale * dy, scale * w, scale * h};
}

UiRect leaderboardLine(size_t i, int screenW, int screenH)
{
    const UiRect panel = hudPanel(HudPanel::Leaderboard, screenW, screenH);
    const float s = uiScale(screenW, screenH);
    return i == 0 ? within(panel, 0, 0, kBoardW, kPanelH, s)
                  : within(panel, 0, kPanelH + kRowH * static_cast<float>(i - 1), kBoardW, kRowH, s);
}

UiRect killFeedLine(size_t i, int screenW, int screenH)
{
    return within(hudPanel(HudPanel::KillFeed, screenW, screenH), 0, kFeedStep * static_cast<float>(i), kFeedW, kRowH,
                  uiScale(screenW, screenH));
}

UiRect wreckedLine(size_t i, int screenW, int screenH)
{
    const UiRect panel = hudPanel(HudPanel::Wrecked, screenW, screenH);
    const float s = uiScale(screenW, screenH);
    return i == 0 ? within(panel, 0, 6, kWreckedW, 44, s) : within(panel, 0, 52, kWreckedW, kRowH, s);
}

UiRect resultsLine(size_t i, int screenW, int screenH)
{
    const UiRect panel = hudPanel(HudPanel::Results, screenW, screenH);
    const float s = uiScale(screenW, screenH);
    const float rowsTop = kResultsPad + kResultsTitleH;
    if (i == 0) {
        return within(panel, 0, kResultsPad, kResultsW, kResultsTitleH, s);
    }
    if (i <= 1 + kResultsRows) { // the column heads, then the rows
        return within(panel, 0, rowsTop + kRowH * static_cast<float>(i - 1), kResultsW, kRowH, s);
    }
    return within(panel, 0, rowsTop + kRowH * static_cast<float>(1 + kResultsRows), kResultsW, kResultsFooterH, s);
}

UiRect hpBar(int screenW, int screenH)
{
    return within(hudPanel(HudPanel::Vitals, screenW, screenH), 12, 10, 220, 20, uiScale(screenW, screenH));
}

UiRect timerBox(int screenW, int screenH)
{
    return within(hudPanel(HudPanel::Vitals, screenW, screenH), 244, 0, 104, kPanelH, uiScale(screenW, screenH));
}

std::string formatTimer(uint32_t ticksLeft)
{
    const uint32_t seconds = secondsUp(ticksLeft);
    const uint32_t ss = seconds % 60;
    return std::to_string(seconds / 60) + (ss < 10 ? ":0" : ":") + std::to_string(ss);
}

namespace {

const sim::StandingRow* rowOf(std::span<const sim::StandingRow> standings, uint8_t seat)
{
    const auto row =
        std::find_if(standings.begin(), standings.end(), [seat](const sim::StandingRow& r) { return r.seat == seat; });
    return row == standings.end() ? nullptr : &*row;
}

} // namespace

std::vector<sim::StandingRow> leaderboardRows(std::span<const sim::StandingRow> standings, uint8_t ownSeat)
{
    constexpr size_t top = kLeaderRows - 1;
    std::vector<sim::StandingRow> rows(standings.begin(), standings.begin() + std::min(top, standings.size()));
    const sim::StandingRow* own = rowOf(standings, ownSeat);
    if (own != nullptr && own >= standings.data() + top) {
        rows.push_back(*own);
    }
    return rows;
}

std::string rankText(std::span<const sim::StandingRow> standings, uint8_t ownSeat)
{
    const sim::StandingRow* own = rowOf(standings, ownSeat);
    return own == nullptr ? std::string() : "#" + std::to_string(own->rank) + " / " + std::to_string(standings.size());
}

std::string weaponText(sim::WeaponKind kind, int ammo, int cooldownTicks)
{
    const std::string left = " · " + std::to_string(ammo);
    const std::string running =
        " · " + std::to_string(secondsUp(static_cast<uint32_t>(std::max(cooldownTicks, 0)))) + "s"; // pressed, on
    switch (kind) {
    case sim::WeaponKind::Stinger:
        return "STINGER" + left;
    case sim::WeaponKind::TriRockets:
        return "TRI-ROCKETS" + left;
    case sim::WeaponKind::PocketMines:
        return "POCKET MINES" + left;
    case sim::WeaponKind::SpikeRing:
        return ammo > 0 ? std::string("SPIKE RING") : "SPIKE RING" + running;
    case sim::WeaponKind::Boomer:
        return "BOOMER" + left;
    case sim::WeaponKind::FrostBlaster:
        return "FROST BLASTER" + left;
    case sim::WeaponKind::Overdrive:
        return ammo > 0 ? std::string("OVERDRIVE") : "OVERDRIVE" + running;
    case sim::WeaponKind::Sentry:
        return "SENTRY";
    case sim::WeaponKind::None:
        break;
    }
    return {}; // None, and any value no weapon has
}

UiRect chargeBar(int screenW, int screenH)
{
    return within(hudPanel(HudPanel::Weapon, screenW, screenH), 12, kWeaponH - 9, kWeaponW - 24, 5,
                  uiScale(screenW, screenH));
}

float chargeFraction(uint32_t ticksHeld)
{
    const float full = sim::weaponDef(sim::WeaponKind::Boomer).fullChargeTicks;
    return std::min(static_cast<float>(ticksHeld) / full, 1.0f);
}

std::string wreckedText(std::optional<uint8_t> killer, uint8_t ownSeat)
{
    return killer ? "WRECKED BY " + seatName(*killer, ownSeat) : std::string("WRECKED");
}

std::string respawnText(uint32_t respawnTicks)
{
    return "Respawning in " + std::to_string(secondsUp(respawnTicks));
}

std::optional<ScreenPoint> worldToScreen(const CameraView& view, core::Vec3 point, int screenW, int screenH)
{
    // raylib's look-at and perspective (BeginMode3D): right = forward x up, fovyDegrees vertical.
    const core::Vec3 forward = normalized(view.target - view.eye);
    const core::Vec3 right = normalized(cross(forward, view.up));
    const core::Vec3 d = point - view.eye;
    const float depth = dot(d, forward);
    if (screenW <= 0 || screenH <= 0 || lengthSq(right) == 0.0f || !(depth >= kNearClipM)) {
        return std::nullopt; // no screen, no direction, or behind the near plane (a NaN too)
    }
    const float halfH = depth * std::tan(view.fovyDegrees * kPi / 360.0f);
    const float halfW = halfH * static_cast<float>(screenW) / static_cast<float>(screenH);
    const float w = static_cast<float>(screenW), h = static_cast<float>(screenH);
    return ScreenPoint{w * 0.5f * (1.0f + dot(d, right) / halfW),
                       h * 0.5f * (1.0f - dot(d, cross(right, forward)) / halfH)};
}

UiRect tagBar(ScreenPoint at, int screenW, int screenH)
{
    const float s = uiScale(screenW, screenH);
    return {at.x - s * kTagBarW / 2.0f, at.y - s * kTagBarH / 2.0f, s * kTagBarW, s * kTagBarH};
}

float healthBarWidth(int health, float fullWidth)
{
    constexpr int full = sim::kMaxHealth;
    return fullWidth * static_cast<float>(std::clamp(health, 0, full)) / static_cast<float>(full);
}

} // namespace kr::game
