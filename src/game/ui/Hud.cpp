// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The HUD: every element on an opaque panel (HudLayout.hpp has the rectangles). M2's frame is drawn in raylib's
// built-in font (D6), exactly as M2 drew it; the match HUD in the HUD font (M3 D19).
#include "game/ui/Hud.hpp"

#include "game/app/SeatName.hpp"
#include "game/render/Palette.hpp"
#include "game/ui/HudLayout.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <raylib.h>
#include <string>
#include <vector>

namespace kr::game {

namespace {

constexpr Color kPanel{kHudPanelColor.r, kHudPanelColor.g, kHudPanelColor.b, kHudPanelColor.a};
constexpr Color kInk{240, 240, 250, 255};
constexpr Color kDim{150, 146, 172, 255};  // the results' column heads
constexpr Color kGold{255, 208, 84, 255};  // your rows, the banner
constexpr Color kBarBack{62, 56, 84, 255}; // a health bar's empty part
constexpr Color kHpGood{92, 200, 104, 255}, kHpLow{226, 74, 52, 255};
constexpr int kLowHealth = 30;
constexpr int kFontPx = 64; // the atlas's glyph size: the HUD's text is at most about this tall at 1080p

Font gFont{}; // the HUD font, once initHud has loaded it

Color rgba(Rgba8 c)
{
    return {c.r, c.g, c.b, c.a};
}

int whole(float v)
{
    return static_cast<int>(std::lround(v));
}

void fill(const UiRect& r, Color c = kPanel)
{
    DrawRectangle(whole(r.x), whole(r.y), whole(r.w), whole(r.h), c);
}

// M2's text: centred in r, in raylib's font. DrawText floors its size at 10 pixels (the default font's own), so below
// the window's 800 x 450 minimum the pause overlay's 16-unit lines come out wider than their panel.
void centred(const char* text, const UiRect& r, float logicalSize, float scale)
{
    const int size = std::max(whole(logicalSize * scale), 10);
    DrawText(text, whole(r.x + (r.w - static_cast<float>(MeasureText(text, size))) / 2.0f),
             whole(r.y + (r.h - static_cast<float>(size)) / 2.0f), size, kInk);
}

// The match HUD's text, in the HUD font (raylib's if it did not load), in r with a 10-unit inset on the aligned side.
enum class Align : uint8_t { Left, Centre, Right };
void label(const std::string& text, const UiRect& r, float logicalSize, float scale, Align align = Align::Centre,
           Color ink = kInk)
{
    const Font font = gFont.texture.id != 0 ? gFont : GetFontDefault();
    const float size = std::max(std::round(logicalSize * scale), 10.0f);
    const float spacing = size / 20.0f;
    const float width = MeasureTextEx(font, text.c_str(), size, spacing).x;
    const float inset = 10.0f * scale;
    const float x = align == Align::Left    ? r.x + inset
                    : align == Align::Right ? r.x + r.w - inset - width
                                            : r.x + (r.w - width) / 2.0f;
    DrawTextEx(font, text.c_str(), {std::round(x), std::round(r.y + (r.h - size) / 2.0f)}, size, spacing, ink);
}

void healthBar(const UiRect& r, int health, Color full)
{
    fill(r, kBarBack);
    fill({r.x, r.y, healthBarWidth(health, r.w), r.h}, full);
}

// Over each listed kart: its name on a small panel, and its health bar in its seat colour.
void drawTags(const HudModel& m, int w, int h, float s)
{
    for (const HudTag& tag : m.tags) {
        const std::optional<ScreenPoint> at = worldToScreen(m.view, tag.position + core::Vec3{0, kTagLiftM, 0}, w, h);
        if (!at) {
            continue;
        }
        const UiRect bar = tagBar(*at, w, h);
        const UiRect name = within(bar, -10, -20, 60, 18, s); // centred over the 40-unit bar
        fill(name);
        label(seatName(tag.seat, m.ownSeat), name, 14, s);
        healthBar(bar, tag.health, rgba(pal::kSeatColors[tag.seat % pal::kSeatColors.size()]));
    }
}

void drawLeaderboard(const HudModel& m, int w, int h, float s)
{
    const UiRect head = leaderboardLine(0, w, h);
    fill(head);
    label(rankText(m.standings, m.ownSeat), head, 24, s);
    const std::vector<sim::StandingRow> rows = leaderboardRows(m.standings, m.ownSeat);
    for (size_t i = 0; i < rows.size(); ++i) {
        const UiRect line = leaderboardLine(i + 1, w, h);
        const Color ink = rows[i].seat == m.ownSeat ? kGold : kInk;
        fill(line);
        label(std::to_string(rows[i].rank) + ". " + seatName(rows[i].seat, m.ownSeat), line, 20, s, Align::Left, ink);
        label(std::to_string(rows[i].score), line, 20, s, Align::Right, ink);
    }
}

// The results' columns: rank, name, score, deaths (logical x and width in the 640-unit panel).
constexpr std::array<std::array<float, 2>, 4> kResultsCells{{{0, 80}, {80, 260}, {340, 140}, {480, 160}}};

void drawResults(const HudModel& m, int w, int h, float s)
{
    const auto row = [s](const UiRect& line, const std::array<std::string, 4>& cells, float size, Color ink) {
        for (size_t c = 0; c < cells.size(); ++c) {
            const UiRect cell{line.x + s * kResultsCells[c][0], line.y, s * kResultsCells[c][1], line.h};
            label(cells[c], cell, size, s, c == 1 ? Align::Left : Align::Centre, ink);
        }
    };
    fill(hudPanel(HudPanel::Results, w, h));
    label(kResultsTitle, resultsLine(0, w, h), 36, s, Align::Centre, kGold);
    row(resultsLine(1, w, h), {kResultsColumns[0], kResultsColumns[1], kResultsColumns[2], kResultsColumns[3]}, 16,
        kDim);
    for (size_t i = 0; i < std::min(m.standings.size(), kResultsRows); ++i) {
        const sim::StandingRow& r = m.standings[i];
        row(resultsLine(2 + i, w, h),
            {std::to_string(r.rank), seatName(r.seat, m.ownSeat), std::to_string(r.score), std::to_string(r.deaths)},
            20, r.seat == m.ownSeat ? kGold : kInk);
    }
    label(kResultsFooter, resultsLine(2 + kResultsRows, w, h), 20, s);
}

// M3's match HUD, under the join message and the pause overlay.
void drawMatch(const HudModel& m, int w, int h, float s)
{
    drawTags(m, w, h, s); // under the panels
    drawLeaderboard(m, w, h, s);

    fill(hudPanel(HudPanel::Vitals, w, h));
    const UiRect hp = hpBar(w, h);
    healthBar(hp, m.health, m.health <= kLowHealth ? kHpLow : kHpGood);
    label(std::to_string(std::max(m.health, 0)), hp, 16, s);
    label(formatTimer(m.ticksLeft), timerBox(w, h), 24, s);

    const UiRect status = hudPanel(HudPanel::Status, w, h);
    fill(status);
    label(statusText(m.fps, m.pingMs), status, kHudTextSize, s);

    if (!m.banner.empty()) {
        const UiRect banner = hudPanel(HudPanel::Banner, w, h);
        fill(banner);
        label(m.banner, banner, 30, s, Align::Centre, kGold);
    }
    for (size_t i = 0; i < std::min(m.killFeed.size(), kFeedLines); ++i) {
        const UiRect line = killFeedLine(i, w, h);
        fill(line);
        label(m.killFeed[i], line, 18, s, Align::Right);
    }
    const std::string weapon = weaponText(m.weapon, m.ammo, m.weaponCooldown);
    if (!weapon.empty()) {
        const UiRect panel = hudPanel(HudPanel::Weapon, w, h);
        fill(panel);
        label(weapon, panel, 26, s);
        if (m.charge) {
            const UiRect bar = chargeBar(w, h);
            fill(bar, kBarBack);
            fill({bar.x, bar.y, bar.w * std::clamp(*m.charge, 0.0f, 1.0f), bar.h}, kGold);
        }
    }
    if (m.wrecked) {
        fill(hudPanel(HudPanel::Wrecked, w, h));
        label(wreckedText(m.killer, m.ownSeat), wreckedLine(0, w, h), 32, s, Align::Centre, kHpLow);
        label(respawnText(m.respawnTicks), wreckedLine(1, w, h), 20, s);
    }
    if (m.results) {
        drawResults(m, w, h, s);
    }
}

} // namespace

bool initHud()
{
    std::vector<int> codepoints;
    for (uint32_t cp = 0; cp < 0x100u; ++cp) {
        if (inHudFont(cp)) {
            codepoints.push_back(static_cast<int>(cp));
        }
    }
    const std::span<const unsigned char> bytes = embeddedHudFont();
    // raylib hands back its own font when it cannot load this one (rtext.c): D19's fallback.
    gFont = LoadFontFromMemory(".ttf", bytes.data(), static_cast<int>(bytes.size()), kFontPx, codepoints.data(),
                               static_cast<int>(codepoints.size()));
    if (gFont.texture.id == GetFontDefault().texture.id) {
        return false;
    }
    GenTextureMipmaps(&gFont.texture); // the text is drawn at many sizes below the atlas's
    SetTextureFilter(gFont.texture, TEXTURE_FILTER_TRILINEAR);
    return true;
}

void shutdownHud()
{
    if (gFont.texture.id != 0) {
        UnloadFont(gFont); // which leaves raylib's own font alone
    }
    gFont = {};
}

void drawHud(const HudModel& m, int screenWidth, int screenHeight)
{
    const float s = uiScale(screenWidth, screenHeight);
    // While match is false, M2's frame pixel for pixel: its panels in raylib's font (review I5).
    const auto say = [&m, s](const char* text, const UiRect& r, float size) {
        m.match ? label(text, r, size, s) : centred(text, r, size, s);
    };
    if (m.match) {
        drawMatch(m, screenWidth, screenHeight, s);
    } else {
        const UiRect title = hudPanel(HudPanel::Title, screenWidth, screenHeight);
        const UiRect status = hudPanel(HudPanel::Status, screenWidth, screenHeight);
        fill(title);
        centred(hudTitle(m.arena).c_str(), title, kHudTextSize, s);
        fill(status);
        centred(statusText(m.fps, m.pingMs).c_str(), status, kHudTextSize, s);
    }
    if (!m.synced) {
        const UiRect join = joinPanel(screenWidth, screenHeight);
        fill(join);
        say(kHudJoining, join, kHudTextSize);
    }
    if (m.paused) {
        fill(pausePanel(screenWidth, screenHeight));
        for (size_t i = 0; i < kPauseLines.size(); ++i) {
            say(kPauseLines[i].text, pauseLine(i, screenWidth, screenHeight), kPauseLines[i].size);
        }
    }
}

} // namespace kr::game
