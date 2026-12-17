// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The HUD. M2's frame (combat off) is drawn in raylib's built-in font (D6) on opaque panels, exactly as M2 drew it; the
// match HUD, v1.2, in the menus' look and font (Menu.hpp's shared drawing): rounded glass panels a little denser than
// the menus' (215 of 255) so white text keeps >= 4.5:1 over the brightest arena, the accent for your own row and the
// main readouts, keycaps for keys. HudLayout.hpp has the rectangles.
#include "game/ui/Hud.hpp"

#include "game/app/SeatName.hpp"
#include "game/render/Palette.hpp"
#include "game/ui/HudLayout.hpp"
#include "game/ui/Menu.hpp"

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
constexpr Rgba8 kGlass{14, 18, 42, 215};
constexpr Rgba8 kChip{14, 18, 42, 255}; // the Status chip: opaque, so its inside is the HUD's alone (the goldens)
constexpr Rgba8 kBarBack{0, 0, 0, 120}; // a bar's empty part
constexpr Rgba8 kHpGood{92, 214, 110, 255}, kHpLow{240, 84, 60, 255};
constexpr int kLowHealth = 30;
constexpr int kFontPx = 64; // the atlas's glyph size: the HUD's text is at most about this tall at 1080p

Font gFont{}; // the HUD font, once initHud has loaded it

int whole(float v)
{
    return static_cast<int>(std::lround(v));
}

void fill(const UiRect& r, Color c = kPanel)
{
    DrawRectangle(whole(r.x), whole(r.y), whole(r.w), whole(r.h), c);
}

// M2's text: centred in r, in raylib's font. DrawText floors its size at 10 pixels (the default font's own).
void centred(const char* text, const UiRect& r, float logicalSize, float scale)
{
    const int size = std::max(whole(logicalSize * scale), 10);
    DrawText(text, whole(r.x + (r.w - static_cast<float>(MeasureText(text, size))) / 2.0f),
             whole(r.y + (r.h - static_cast<float>(size)) / 2.0f), size, kInk);
}

// The match HUD's pieces, in logical units times s (uiScale); the menus' helpers take pixels and menuScale (s / 1.5).
struct Ui {
    float s;
    [[nodiscard]] float ms() const { return s / 1.5f; }
    void panel(const UiRect& r, Rgba8 fill = kGlass, float radius = 12.0f, bool shadow = true) const
    {
        drawUiPanel(r, radius * s, fill, ms(), shadow);
    }
    // Text with a 12-unit inset on the aligned side, shadowed when it is light.
    void text(const std::string& t, const UiRect& r, float size, Rgba8 ink = kUiInk, TextAlign a = TextAlign::Centre,
              bool bold = false) const
    {
        const float inset = a == TextAlign::Centre ? 0.0f : 12.0f * s;
        const UiRect box{a == TextAlign::Left ? r.x + inset : r.x, r.y, r.w - inset, r.h};
        drawUiText(t, box, size * s, ink, a, ink.r + ink.g + ink.b > 384, bold, kHudMinText * s);
    }
    void bar(const UiRect& r, float fraction, Rgba8 full) const
    {
        drawUiPanel(r, r.h / 2.0f, kBarBack, ms(), false);
        const float w = r.w * std::clamp(fraction, 0.0f, 1.0f);
        if (w > 0.5f) {
            DrawRectangleRounded({r.x, r.y, std::max(w, r.h), r.h}, 1.0f, 8, {full.r, full.g, full.b, full.a});
        }
    }
    // A pill fitted to the text, against r's right edge (or centred), and the text in it.
    void pill(const std::string& t, const UiRect& r, float size, Rgba8 fill, Rgba8 ink, bool right) const
    {
        const float w = std::min(uiTextWidth(t, size * s) + 28.0f * s, r.w);
        const UiRect p{right ? r.x + r.w - w : r.x + (r.w - w) / 2.0f, r.y, w, r.h};
        panel(p, fill, r.h / (2.0f * s), true);
        text(t, p, size, ink, TextAlign::Centre, ink.r + ink.g + ink.b < 384);
    }
};

// Over each listed kart: its name on a small pill, and its health bar in its seat colour.
void drawTags(const HudModel& m, int w, int h, const Ui& ui)
{
    for (const HudTag& tag : m.tags) {
        const std::optional<ScreenPoint> at = worldToScreen(m.view, tag.position + core::Vec3{0, kTagLiftM, 0}, w, h);
        if (!at) {
            continue;
        }
        const UiRect bar = tagBar(*at, w, h);
        ui.pill(seatName(tag.seat, m.ownSeat), within(bar, -38, -28, 120, 24, ui.s), kHudSmallText, kGlass, kUiInk,
                false);
        const Rgba8 seat = pal::kSeatColors[tag.seat % pal::kSeatColors.size()];
        ui.bar(bar, healthBarWidth(tag.health, 1.0f), seat);
    }
}

void drawLeaderboard(const HudModel& m, int w, int h, const Ui& ui)
{
    ui.panel(hudPanel(HudPanel::Leaderboard, w, h));
    const UiRect head = leaderboardLine(0, w, h);
    ui.text(rankText(m.standings, m.ownSeat), head, kHudBigText, kUiAccent, TextAlign::Left, true);
    ui.text("SCORE", head, kHudSmallText, kUiDim, TextAlign::Right);
    const std::vector<sim::StandingRow> rows = leaderboardRows(m.standings, m.ownSeat);
    for (size_t i = 0; i < rows.size(); ++i) {
        const UiRect line = leaderboardLine(i + 1, w, h);
        const bool own = rows[i].seat == m.ownSeat;
        if (own) { // your row: accent filled, dark ink, bold, so it is not colour alone
            ui.panel(within(line, 6, 1, (line.w / ui.s) - 12, (line.h / ui.s) - 2, ui.s), kUiAccent, 8, false);
        }
        const Rgba8 ink = own ? kUiInkDark : kUiInk;
        ui.text(std::to_string(rows[i].rank) + ".  " + seatName(rows[i].seat, m.ownSeat), line, kHudTextSize, ink,
                TextAlign::Left, own);
        ui.text(std::to_string(rows[i].score), line, kHudTextSize, ink, TextAlign::Right, own);
    }
}

// M3's match HUD, under the join message.
void drawMatch(const HudModel& m, int w, int h, const Ui& ui)
{
    drawTags(m, w, h, ui); // under the panels
    drawLeaderboard(m, w, h, ui);

    ui.panel(hudPanel(HudPanel::Vitals, w, h));
    const UiRect hp = hpBar(w, h);
    ui.bar(hp, healthBarWidth(m.health, 1.0f), m.health <= kLowHealth ? kHpLow : kHpGood);
    ui.text(std::to_string(std::max(m.health, 0)) + " HP", hp, kHudSmallText);
    ui.text(formatTimer(m.ticksLeft), timerBox(w, h), kHudBigText, kUiInk, TextAlign::Centre, true);

    const UiRect status = hudPanel(HudPanel::Status, w, h);
    ui.panel(status, kChip, status.h / (2.0f * ui.s), false);
    ui.text(statusText(m.fps, m.pingMs), status, kHudSmallText, kUiDim);

    if (!m.banner.empty()) {
        ui.pill(m.banner, hudPanel(HudPanel::Banner, w, h), kHudBannerText, kUiAccent, kUiInkDark, false);
    }
    for (size_t i = 0; i < std::min(m.killFeed.size(), kFeedLines); ++i) {
        ui.pill(m.killFeed[i], killFeedLine(i, w, h), kHudSmallText, kGlass, kUiInk, true);
    }
    const std::string weapon = weaponText(m.weapon, m.ammo, m.weaponCooldown);
    if (!weapon.empty()) {
        const UiRect panel = hudPanel(HudPanel::Weapon, w, h);
        ui.panel(panel);
        const UiRect line = within(panel, 0, 4, panel.w / ui.s, 40, ui.s);
        ui.text(weapon, line, kHudTextSize, kUiAccent, TextAlign::Left, true);
        if (!m.fireKey.empty()) { // the key that fires it, as a keycap at the right
            const float capH = 28.0f * ui.s, px = kHudSmallText * ui.s;
            const float capW = m.gamepad && m.fireKey.size() == 1 ? capH : uiTextWidth(m.fireKey, px) + capH * 0.5f;
            drawKeycap(m.fireKey, line.x + line.w - 12.0f * ui.s - std::max(capW, capH),
                       line.y + (line.h - capH) / 2.0f, capH, px, m.gamepad);
        }
        if (m.weapon == sim::WeaponKind::Boomer) { // its charge, while fire is held
            ui.bar(chargeBar(w, h), m.charge.value_or(0.0f), kUiAccent);
        }
    }
    if (m.wrecked) {
        const UiRect panel = hudPanel(HudPanel::Wrecked, w, h);
        ui.panel(panel);
        DrawRectangleRounded({panel.x + 18.0f * ui.s, panel.y, panel.w - 36.0f * ui.s, 5.0f * ui.s}, 1.0f, 6,
                             {kHpLow.r, kHpLow.g, kHpLow.b, kHpLow.a}); // a red edge: the bad news
        ui.text(wreckedText(m.killer, m.ownSeat), wreckedLine(0, w, h), kHudHeadline, kUiInk, TextAlign::Centre, true);
        ui.text(respawnText(m.respawnTicks), wreckedLine(1, w, h), kHudTextSize, kUiAccent);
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
    const Ui ui{s};
    if (m.match) {
        if (!m.results) { // the results are a menu over the match, with their own card
            drawMatch(m, screenWidth, screenHeight, ui);
        }
    } else { // M2's frame pixel for pixel: its panels in raylib's font (review I5)
        const UiRect title = hudPanel(HudPanel::Title, screenWidth, screenHeight);
        const UiRect status = hudPanel(HudPanel::Status, screenWidth, screenHeight);
        fill(title);
        centred(hudTitle(m.arena).c_str(), title, kHudTextSize, s);
        fill(status);
        centred(statusText(m.fps, m.pingMs).c_str(), status, kHudTextSize, s);
    }
    if (!m.synced) {
        const UiRect join = joinPanel(screenWidth, screenHeight);
        if (m.match) {
            ui.panel(join);
            ui.text(kHudJoining, join, kHudTextSize);
        } else {
            fill(join);
            centred(kHudJoining, join, kHudTextSize, s);
        }
    }
}

void drawResultsCard(const HudModel& m, int xpGained, int level, float levelProgress, int w, int h)
{
    const Ui ui{uiScale(w, h)};
    ui.panel(hudPanel(HudPanel::Results, w, h), kGlass, 16);
    const auto row = [&ui](const UiRect& line, const std::array<std::string, 4>& cells, float size, Rgba8 ink,
                           bool bold) {
        for (size_t c = 0; c < cells.size(); ++c) {
            const UiRect cell{line.x + ui.s * kResultsCells[c][0], line.y, ui.s * kResultsCells[c][1], line.h};
            ui.text(cells[c], cell, size, ink, c == 1 ? TextAlign::Left : TextAlign::Centre, bold);
        }
    };
    row(resultsLine(0, w, h), {kResultsColumns[0], kResultsColumns[1], kResultsColumns[2], kResultsColumns[3]},
        kHudSmallText, kUiDim, false);
    for (size_t i = 0; i < std::min(m.standings.size(), kResultsRows); ++i) {
        const sim::StandingRow& r = m.standings[i];
        const UiRect line = resultsLine(1 + i, w, h);
        const bool own = r.seat == m.ownSeat;
        if (own) {
            ui.panel(within(line, 8, 1, (line.w / ui.s) - 16, (line.h / ui.s) - 2, ui.s), kUiAccent, 8, false);
        }
        row(line,
            {std::to_string(r.rank), seatName(r.seat, m.ownSeat), std::to_string(r.score), std::to_string(r.deaths)},
            kHudTextSize, own ? kUiInkDark : kUiInk, own);
    }
    const UiRect xp = resultsLine(1 + kResultsRows, w, h);
    const UiRect gained{xp.x + 8.0f * ui.s, xp.y, 150.0f * ui.s, xp.h};
    ui.text("+" + std::to_string(xpGained) + " XP", gained, kHudBigText, kUiAccent, TextAlign::Left, true);
    ui.text("LEVEL " + std::to_string(level), {gained.x + gained.w, xp.y, 120.0f * ui.s, xp.h}, kHudSmallText);
    const float barX = gained.x + gained.w + 128.0f * ui.s;
    ui.bar({barX, xp.y + xp.h / 2.0f - 6.0f * ui.s, xp.x + xp.w - 22.0f * ui.s - barX, 12.0f * ui.s}, levelProgress,
           kUiAccent);
}

void drawControlsCard(std::span<const ControlRow> rows, int w, int h)
{
    const Ui ui{uiScale(w, h)};
    ui.panel(hudPanel(HudPanel::Results, w, h), kGlass, 16);
    const auto cell = [&ui](const UiRect& line, size_t c) {
        return UiRect{line.x + ui.s * kResultsCells[c][0], line.y, ui.s * kResultsCells[c][1], line.h};
    };
    const UiRect head = resultsLine(0, w, h);
    const float capH = 24.0f * ui.s, px = kHudMinText * ui.s, gap = 6.0f * ui.s;
    ui.text("KEYBOARD", {cell(head, 1).x + ui.s * 120, head.y, cell(head, 1).w, head.h}, kHudSmallText, kUiDim,
            TextAlign::Left);
    ui.text("GAMEPAD", {cell(head, 2).x + ui.s * 80, head.y, ui.s * 180, head.h}, kHudSmallText, kUiDim,
            TextAlign::Left);
    for (size_t i = 0; i < rows.size() && i < kResultsRows; ++i) {
        const UiRect line = resultsLine(1 + i, w, h);
        ui.text(rows[i].action, {line.x, line.y, ui.s * 220, line.h}, kHudTextSize, kUiInk, TextAlign::Left);
        const float y = line.y + (line.h - capH) / 2.0f;
        float x = cell(line, 1).x + ui.s * 120;
        for (const std::string& k : rows[i].keys) {
            x += drawKeycap(k, x, y, capH, px, false) + gap;
        }
        x = cell(line, 2).x + ui.s * 80;
        for (const std::string& b : rows[i].pad) {
            x += drawKeycap(b, x, y, capH, px, true) + gap;
        }
    }
}

} // namespace kr::game
