// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The HUD's layout and strings, which need no window (and no raylib: rule P6).
#include "game/ui/HudLayout.hpp"

#include "game/app/SeatName.hpp"
#include "game/ui/Hud.hpp"
#include "sim/world/Arenas.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace kr::game;
using doctest::Approx;

namespace {

struct Size {
    int w, h;
};
constexpr std::array<Size, 5> kSizes{{{1280, 720}, {1920, 1080}, {2560, 1080}, {800, 450}, {640, 360}}};

bool onScreen(const UiRect& r, int w, int h)
{
    return r.w > 0 && r.h > 0 && r.x >= 0 && r.y >= 0 && r.x + r.w <= static_cast<float>(w) + 0.001f &&
           r.y + r.h <= static_cast<float>(h) + 0.001f;
}

bool overlap(const UiRect& a, const UiRect& b)
{
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

bool inside(const UiRect& r, const UiRect& outer)
{
    return r.x >= outer.x - 0.001f && r.y >= outer.y - 0.001f && r.x + r.w <= outer.x + outer.w + 0.001f &&
           r.y + r.h <= outer.y + outer.h + 0.001f;
}

// Every code point of a UTF-8 string; 0xFFFFFFFF for a malformed byte.
std::vector<uint32_t> codepoints(std::string_view s)
{
    std::vector<uint32_t> out;
    for (size_t i = 0; i < s.size();) {
        const auto lead = static_cast<uint8_t>(s[i]);
        const size_t n = lead < 0x80           ? 1
                         : (lead >> 5) == 0x6  ? 2
                         : (lead >> 4) == 0xE  ? 3
                         : (lead >> 3) == 0x1E ? 4
                                               : 0;
        if (n == 0 || i + n > s.size()) {
            out.push_back(0xFFFFFFFFu);
            ++i;
            continue;
        }
        uint32_t cp = n == 1 ? lead : lead & (0xFFu >> (n + 1));
        for (size_t k = 1; k < n; ++k) {
            cp = (cp << 6) | (static_cast<uint8_t>(s[i + k]) & 0x3Fu);
        }
        out.push_back(cp);
        i += n;
    }
    return out;
}

std::vector<std::string> everyHudString()
{
    std::vector<std::string> all{kHudJoining,     formatFps(144),       formatPing(-1),
                                 formatPing(120), statusText(144, 120), statusText(0, -1)};
    for (int id = 0; id < kr::sim::kArenaCount; ++id) {
        all.push_back(hudTitle(static_cast<kr::sim::ArenaId>(id)));
    }
    for (const PauseLine& line : kPauseLines) {
        all.emplace_back(line.text);
    }
    return all;
}

} // namespace

TEST_SUITE("game/hud-layout") {
TEST_CASE("the scale is min(w / 1280, h / 720)")
{
    CHECK(uiScale(1280, 720) == Approx(1.0f));
    CHECK(uiScale(1920, 1080) == Approx(1.5f));
    CHECK(uiScale(2560, 1080) == Approx(1.5f)); // the height limits it
    CHECK(uiScale(800, 450) == Approx(0.625f));
    CHECK(uiScale(640, 640) == Approx(0.5f)); // and the width, when that is smaller
}

TEST_CASE("anchored at 1280 x 720 (s = 1)")
{
    const UiRect tl = anchored(0, 0, 16, 16, 100, 40, 1280, 720);
    CHECK(tl.x == Approx(16.0f));
    CHECK(tl.y == Approx(16.0f));
    CHECK(tl.w == Approx(100.0f));
    CHECK(tl.h == Approx(40.0f));
    const UiRect br = anchored(1, 1, -16, -16, 100, 40, 1280, 720);
    CHECK(br.x == Approx(1280.0f - 16.0f - 100.0f));
    CHECK(br.y == Approx(720.0f - 16.0f - 40.0f));
    const UiRect mid = anchored(0.5f, 0.5f, 0, 0, 100, 40, 1280, 720);
    CHECK(mid.x == Approx(590.0f));
    CHECK(mid.y == Approx(340.0f));
}

TEST_CASE("anchored at 1920 x 1080 (s = 1.5): sizes and offsets both scale")
{
    const UiRect tl = anchored(0, 0, 16, 16, 100, 40, 1920, 1080);
    CHECK(tl.x == Approx(24.0f));
    CHECK(tl.y == Approx(24.0f));
    CHECK(tl.w == Approx(150.0f));
    CHECK(tl.h == Approx(60.0f));
    const UiRect tr = anchored(1, 0, -16, 16, 100, 40, 1920, 1080);
    CHECK(tr.x == Approx(1920.0f - 24.0f - 150.0f));
}

TEST_CASE("anchored at 2560 x 1080 (s = 1.5): the extra width is between the anchors, not squeezed into 16:9")
{
    const UiRect tl = anchored(0, 0, 16, 16, 100, 40, 2560, 1080);
    const UiRect tr = anchored(1, 0, -16, 16, 100, 40, 2560, 1080);
    const UiRect mid = anchored(0.5f, 0.5f, 0, 0, 100, 40, 2560, 1080);
    CHECK(tl.x == Approx(24.0f));
    CHECK(tr.x + tr.w == Approx(2560.0f - 24.0f));
    CHECK(mid.x == Approx((2560.0f - 150.0f) / 2.0f));
    CHECK(tl.w == Approx(150.0f)); // the scale is the height's
}

TEST_CASE("anchored at 800 x 450 (s = 0.625)")
{
    const UiRect tl = anchored(0, 0, 16, 16, 100, 40, 800, 450);
    CHECK(tl.x == Approx(10.0f));
    CHECK(tl.w == Approx(62.5f));
    CHECK(tl.h == Approx(25.0f));
}

TEST_CASE("a top-right rectangle touches the right-hand margin, whatever the size")
{
    for (const Size& s : kSizes) {
        CAPTURE(s.w);
        CAPTURE(s.h);
        const UiRect tr = anchored(1, 0, -kUiMargin, kUiMargin, 200, 40, s.w, s.h);
        CHECK(tr.x + tr.w == Approx(static_cast<float>(s.w) - kUiMargin * uiScale(s.w, s.h)));
        const UiRect status = hudPanel(HudPanel::Status, s.w, s.h);
        CHECK(status.x + status.w == Approx(static_cast<float>(s.w) - kUiMargin * uiScale(s.w, s.h)));
        const UiRect title = hudPanel(HudPanel::Title, s.w, s.h);
        CHECK(title.x == Approx(kUiMargin * uiScale(s.w, s.h)));
    }
}

TEST_CASE("the panels lie on screen and do not overlap, at five sizes")
{
    for (const Size& s : kSizes) {
        CAPTURE(s.w);
        CAPTURE(s.h);
        const UiRect title = hudPanel(HudPanel::Title, s.w, s.h);
        const UiRect status = hudPanel(HudPanel::Status, s.w, s.h);
        CHECK(onScreen(title, s.w, s.h));
        CHECK(onScreen(status, s.w, s.h));
        CHECK_FALSE(overlap(title, status));
        for (const UiRect& middle : {joinPanel(s.w, s.h), pausePanel(s.w, s.h)}) {
            CHECK(onScreen(middle, s.w, s.h));
            CHECK_FALSE(overlap(title, middle));
            CHECK_FALSE(overlap(status, middle));
        }
    }
}

TEST_CASE("the panels are fixed logical widths: they scale with the screen and measure no text")
{
    for (const HudPanel p : {HudPanel::Title, HudPanel::Status}) {
        const UiRect base = hudPanel(p, 1280, 720);
        const UiRect big = hudPanel(p, 1920, 1080);
        CHECK(big.w == Approx(base.w * 1.5f));
        CHECK(big.h == Approx(base.h * 1.5f));
    }
    CHECK(pausePanel(1920, 1080).w == Approx(pausePanel(1280, 720).w * 1.5f));
}

TEST_CASE("every element, the overlay and its lines included, lies on screen at 800 x 450")
{
    constexpr int w = 800, h = 450;
    CHECK(onScreen(hudPanel(HudPanel::Title, w, h), w, h));
    CHECK(onScreen(hudPanel(HudPanel::Status, w, h), w, h));
    CHECK(onScreen(joinPanel(w, h), w, h));
    const UiRect pause = pausePanel(w, h);
    REQUIRE(onScreen(pause, w, h));
    for (size_t i = 0; i < kPauseLines.size(); ++i) {
        CAPTURE(i);
        const UiRect line = pauseLine(i, w, h);
        CHECK(onScreen(line, w, h));
        CHECK(inside(line, pause));
        if (i > 0) {
            CHECK_FALSE(overlap(line, pauseLine(i - 1, w, h)));
        }
    }
}

TEST_CASE("the pause overlay lists the controls, fire included (M3)")
{
    CHECK(std::string_view(kPauseLines[0].text) == "PAUSED");
    CHECK(std::string_view(kPauseLines[1].text) == "Esc - resume");
    CHECK(std::string_view(kPauseLines[2].text) == "Q - quit");
    CHECK(std::string_view(kPauseLines[3].text).find("F11 fullscreen") != std::string_view::npos);
    CHECK(std::string_view(kPauseLines[3].text).find("F12 screenshot") != std::string_view::npos);
    CHECK(std::string_view(kPauseLines[4].text).find("Gamepad: left stick steer") != std::string_view::npos);
    CHECK(std::string_view(kPauseLines.back().text) == "Space / pad A, RB fire");
}

TEST_CASE("M6: with combat off the title panel names the match's arena; Proving Grounds' text is M2's, as the goldens "
          "need")
{
    CHECK(hudTitle(kr::sim::ArenaId::ProvingGrounds) == "PRACTICE · PROVING GROUNDS");
    CHECK(hudTitle(kr::sim::ArenaId::LavaIsle) == "PRACTICE · LAVA ISLE");
    CHECK(hudTitle(kr::sim::ArenaId::SkyDocks) == "PRACTICE · SKY DOCKS");
    CHECK(HudModel{}.arena == kr::sim::ArenaId::ProvingGrounds); // a model that names none keeps M2's text
}

TEST_CASE("the readouts: -- ms until the first RTT sample")
{
    CHECK(formatPing(-1) == "-- ms");
    CHECK(formatPing(12) == "12 ms");
    CHECK(formatPing(0) == "0 ms");
    CHECK(formatFps(60) == "60 FPS");
    CHECK(statusText(60, 12) == "60 FPS · 12 ms");
    CHECK(statusText(60, -1) == "60 FPS · -- ms");
}

TEST_CASE("every HUD string is in raylib's default font: no character above U+00FF")
{
    for (const std::string& text : everyHudString()) {
        CAPTURE(text);
        for (const uint32_t cp : codepoints(text)) {
            CHECK(cp >= 0x20u);
            CHECK(cp < 0x100u);
        }
    }
}

TEST_CASE("the panel colour is opaque, as in R1")
{
    CHECK(kHudPanelColor.r == 24);
    CHECK(kHudPanelColor.g == 20);
    CHECK(kHudPanelColor.b == 40);
    CHECK(kHudPanelColor.a == 255);
}

// ---- M3's full HUD (Task 9) -------------------------------------------------------------------------------------

TEST_CASE("the match HUD: at five sizes every panel is on screen and no two overlap")
{
    constexpr std::array<HudPanel, 7> kPanels{HudPanel::Leaderboard, HudPanel::Vitals,   HudPanel::Status,
                                              HudPanel::Banner,      HudPanel::KillFeed, HudPanel::Weapon,
                                              HudPanel::Wrecked};
    for (const Size& s : kSizes) {
        CAPTURE(s.w);
        CAPTURE(s.h);
        for (size_t i = 0; i < kPanels.size(); ++i) {
            CAPTURE(i);
            const UiRect a = hudPanel(kPanels[i], s.w, s.h);
            CHECK(onScreen(a, s.w, s.h));
            for (size_t j = i + 1; j < kPanels.size(); ++j) {
                CAPTURE(j);
                CHECK_FALSE(overlap(a, hudPanel(kPanels[j], s.w, s.h)));
            }
        }
        // The overlays go over everything, as the pause overlay does.
        CHECK(onScreen(hudPanel(HudPanel::Results, s.w, s.h), s.w, s.h));
        CHECK(onScreen(pausePanel(s.w, s.h), s.w, s.h));
    }
}

TEST_CASE("the match HUD: Status is exactly M2's rectangle, and the leaderboard takes the title's corner")
{
    const UiRect big = hudPanel(HudPanel::Status, 1280, 720);
    CHECK(big.x == 1044.0f);
    CHECK(big.y == 16.0f);
    CHECK(big.w == 220.0f);
    CHECK(big.h == 40.0f);
    const UiRect small = hudPanel(HudPanel::Status, 640, 360);
    CHECK(small.x == 522.0f);
    CHECK(small.y == 8.0f);
    CHECK(small.w == 110.0f);
    CHECK(small.h == 20.0f);
    for (const Size& s : kSizes) {
        const UiRect title = hudPanel(HudPanel::Title, s.w, s.h);
        const UiRect board = hudPanel(HudPanel::Leaderboard, s.w, s.h);
        CHECK(board.x == title.x);
        CHECK(board.y == title.y);
    }
}

TEST_CASE("the match HUD: each panel's lines lie inside it, one under another")
{
    for (const Size& s : kSizes) {
        CAPTURE(s.w);
        CAPTURE(s.h);
        const auto stacked = [&s](HudPanel p, size_t count, UiRect (*line)(size_t, int, int)) {
            const UiRect panel = hudPanel(p, s.w, s.h);
            for (size_t i = 0; i < count; ++i) {
                CAPTURE(i);
                const UiRect r = line(i, s.w, s.h);
                CHECK(r.h > 0.0f);
                CHECK(inside(r, panel));
                if (i > 0) {
                    CHECK(r.y >= line(i - 1, s.w, s.h).y + line(i - 1, s.w, s.h).h - 0.001f);
                }
            }
        };
        stacked(HudPanel::Leaderboard, 1 + kLeaderRows, leaderboardLine);
        stacked(HudPanel::KillFeed, kFeedLines, killFeedLine);
        stacked(HudPanel::Wrecked, 2, wreckedLine);
        stacked(HudPanel::Results, 3 + kResultsRows, resultsLine);
        const UiRect vitals = hudPanel(HudPanel::Vitals, s.w, s.h);
        CHECK(inside(hpBar(s.w, s.h), vitals));
        CHECK(inside(timerBox(s.w, s.h), vitals));
        CHECK_FALSE(overlap(hpBar(s.w, s.h), timerBox(s.w, s.h)));
    }
}

TEST_CASE("within: a rectangle at logical offsets inside another, scaled")
{
    const UiRect outer{100.0f, 50.0f, 300.0f, 80.0f};
    const UiRect r = within(outer, 10.0f, 20.0f, 40.0f, 8.0f, 0.5f);
    CHECK(r.x == Approx(105.0f));
    CHECK(r.y == Approx(60.0f));
    CHECK(r.w == Approx(20.0f));
    CHECK(r.h == Approx(4.0f));
}

TEST_CASE("formatTimer: m:ss of the ticks left, rounded up to the whole second")
{
    CHECK(formatTimer(10800) == "3:00");
    CHECK(formatTimer(59) == "0:01");
    CHECK(formatTimer(0) == "0:00");
    CHECK(formatTimer(60) == "0:01");
    CHECK(formatTimer(61) == "0:02");
    CHECK(formatTimer(600 * 60) == "10:00"); // --match-seconds' longest
    CHECK(formatTimer(65 * 60) == "1:05");
}

TEST_CASE("the leaderboard: the top 3, and your row under them when you are lower")
{
    using kr::sim::StandingRow;
    const std::vector<StandingRow> table{{4, 1, 9, 0}, {0, 2, 7, 1}, {2, 3, 5, 2}, {1, 4, 3, 0},
                                         {6, 5, 2, 4}, {5, 5, 2, 4}, {3, 7, 0, 1}, {7, 8, 0, 3}};
    SUBCASE("you inside the top 3: just the top 3")
    {
        const std::vector<StandingRow> rows = leaderboardRows(table, 0);
        REQUIRE(rows.size() == 3);
        CHECK(rows[0].seat == 4);
        CHECK(rows[1].seat == 0);
        CHECK(rows[2].seat == 2);
        CHECK(rankText(table, 0) == "#2 / 8");
    }
    SUBCASE("you lower: the top 3, then you")
    {
        const std::vector<StandingRow> rows = leaderboardRows(table, 5);
        REQUIRE(rows.size() == 4);
        CHECK(rows[0].seat == 4);
        CHECK(rows[2].seat == 2);
        CHECK(rows[3].seat == 5);
        CHECK(rows[3].rank == 5); // a shared rank stays shared
        CHECK(rankText(table, 5) == "#5 / 8");
        CHECK(rankText(table, 7) == "#8 / 8");
    }
    SUBCASE("fewer than 3 karts, and a seat that is not in the table")
    {
        const std::vector<StandingRow> two{{1, 1, 2, 0}, {0, 2, 0, 1}};
        CHECK(leaderboardRows(two, 0).size() == 2);
        CHECK(leaderboardRows(table, 9).size() == 3);
        CHECK(rankText(table, 9).empty());
        CHECK(leaderboardRows({}, 0).empty());
    }
}

TEST_CASE("the weapon panel's text for each kind: ammo left, and the Spike Ring's seconds")
{
    using kr::sim::WeaponKind;
    CHECK(weaponText(WeaponKind::None, 0, 0).empty()); // no weapon: no panel
    CHECK(weaponText(WeaponKind::Stinger, 120, 0) == "STINGER · 120");
    CHECK(weaponText(WeaponKind::Stinger, 37, 2) == "STINGER · 37");
    CHECK(weaponText(WeaponKind::TriRockets, 3, 0) == "TRI-ROCKETS · 3");
    CHECK(weaponText(WeaponKind::TriRockets, 0, 15) == "TRI-ROCKETS · 0"); // spent, until its cooldown clears it
    CHECK(weaponText(WeaponKind::PocketMines, 2, 15) == "POCKET MINES · 2");
    CHECK(weaponText(WeaponKind::SpikeRing, 1, 0) == "SPIKE RING");        // not pressed yet
    CHECK(weaponText(WeaponKind::SpikeRing, 0, 359) == "SPIKE RING · 6s"); // active: seconds left, rounded up
    CHECK(weaponText(WeaponKind::SpikeRing, 0, 60) == "SPIKE RING · 1s");
    CHECK(weaponText(WeaponKind::SpikeRing, 0, 1) == "SPIKE RING · 1s");
    CHECK(weaponText(static_cast<WeaponKind>(9), 3, 0).empty()); // a value no weapon has
}

TEST_CASE("M6: the new weapons' panels: ammo left, and Overdrive's seconds while it runs, as the Spike Ring's")
{
    using kr::sim::WeaponKind;
    CHECK(weaponText(WeaponKind::Boomer, 4, 0) == "BOOMER · 4");
    CHECK(weaponText(WeaponKind::Boomer, 3, 30) == "BOOMER · 3");
    CHECK(weaponText(WeaponKind::FrostBlaster, 2, 15) == "FROST BLASTER · 2");
    CHECK(weaponText(WeaponKind::Overdrive, 1, 0) == "OVERDRIVE");        // not pressed yet
    CHECK(weaponText(WeaponKind::Overdrive, 0, 299) == "OVERDRIVE · 5s"); // on: seconds left, rounded up
    CHECK(weaponText(WeaponKind::Overdrive, 0, 1) == "OVERDRIVE · 1s");
    CHECK(weaponText(WeaponKind::Sentry, 1, 0) == "SENTRY");
}

TEST_CASE("M6: the Boomer's charge bar lies inside the weapon panel, under its text, at every size")
{
    for (const auto& [w, h] : {std::pair{1280, 720}, std::pair{640, 360}, std::pair{2560, 1080}}) {
        CAPTURE(w);
        const UiRect panel = hudPanel(HudPanel::Weapon, w, h);
        const UiRect bar = chargeBar(w, h);
        CHECK(bar.w > 0.5f * panel.w);
        CHECK(bar.h > 0.0f);
        CHECK(bar.x >= panel.x);
        CHECK(bar.x + bar.w <= panel.x + panel.w + 1e-3f);
        CHECK(bar.y >= panel.y + 0.5f * panel.h); // the lower half: the text keeps the middle
        CHECK(bar.y + bar.h <= panel.y + panel.h + 1e-3f);
    }
    CHECK(chargeFraction(0) == 0.0f);
    CHECK(chargeFraction(30) == doctest::Approx(0.5f));
    CHECK(chargeFraction(60) == 1.0f); // full charge (fullChargeTicks), and no further
    CHECK(chargeFraction(200) == 1.0f);
}

TEST_CASE("while wrecked: who wrecked you, and the seconds to the respawn")
{
    CHECK(wreckedText(uint8_t{2}, 0) == "WRECKED BY KART 3");
    CHECK(wreckedText(std::nullopt, 0) == "WRECKED"); // a void death with no attacker
    CHECK(respawnText(180) == "Respawning in 3");
    CHECK(respawnText(61) == "Respawning in 2");
    CHECK(respawnText(1) == "Respawning in 1");
}

TEST_CASE("worldToScreen: the view axis is the screen centre, behind the camera is nothing")
{
    CameraView view;
    view.eye = {3.0f, 2.0f, -4.0f};
    view.target = {3.0f, 2.0f, 6.0f}; // looking along +z
    const std::optional<ScreenPoint> centre = worldToScreen(view, {3.0f, 2.0f, 20.0f}, 1280, 720);
    REQUIRE(centre.has_value());
    CHECK(centre->x == Approx(640.0f));
    CHECK(centre->y == Approx(360.0f));
    CHECK_FALSE(worldToScreen(view, {3.0f, 2.0f, -10.0f}, 1280, 720).has_value()); // behind
    CHECK_FALSE(worldToScreen(view, {3.0f, 2.0f, -3.9f}, 1280, 720).has_value());  // nearer than the near plane
    // The vertical field of view's edge is the top of the screen.
    const float up = 10.0f * std::tan(55.0f * 0.5f * 3.14159265f / 180.0f);
    const std::optional<ScreenPoint> top = worldToScreen(view, {3.0f, 2.0f + up, 6.0f}, 1280, 720);
    REQUIRE(top.has_value());
    CHECK(top->x == Approx(640.0f));
    CHECK(top->y == Approx(0.0f).epsilon(0.001));
    // raylib's look-at: looking along +z with +y up, world -x is on the right.
    const std::optional<ScreenPoint> right = worldToScreen(view, {1.0f, 2.0f, 6.0f}, 1280, 720);
    REQUIRE(right.has_value());
    CHECK(right->x > 640.0f);
    CHECK(right->y == Approx(360.0f));
    // A view with no direction draws no tags.
    CHECK_FALSE(worldToScreen(CameraView{}, {0.0f, 0.0f, 5.0f}, 1280, 720).has_value());
}

TEST_CASE("health bars: the fill is proportional to health, clamped to 0-100")
{
    CHECK(healthBarWidth(100, 40.0f) == Approx(40.0f));
    CHECK(healthBarWidth(50, 40.0f) == Approx(20.0f));
    CHECK(healthBarWidth(25, 200.0f) == Approx(50.0f));
    CHECK(healthBarWidth(0, 40.0f) == Approx(0.0f));
    CHECK(healthBarWidth(-5, 40.0f) == Approx(0.0f));
    CHECK(healthBarWidth(250, 40.0f) == Approx(40.0f));
    // A tag's bar is 40 x 5 logical units, centred over the kart's point.
    const UiRect bar = tagBar({500.0f, 300.0f}, 1280, 720);
    CHECK(bar.w == Approx(40.0f));
    CHECK(bar.h == Approx(5.0f));
    CHECK(bar.x + bar.w / 2.0f == Approx(500.0f));
    CHECK(tagBar({500.0f, 300.0f}, 640, 360).w == Approx(20.0f));
}

TEST_CASE("the HUD font's codepoints: 32-126 but '|', and the middle dot")
{
    int count = 0;
    for (uint32_t cp = 0; cp < 0x110000u; ++cp) {
        count += inHudFont(cp) ? 1 : 0;
    }
    CHECK(count == 95);
    CHECK(inHudFont(0x20u));
    CHECK(inHudFont(0x7Eu));
    CHECK(inHudFont(0xB7u));
    CHECK_FALSE(inHudFont(0x7Cu)); // Lilita One's '|' is taller than the atlas's 64 px, which raylib warns of
    CHECK_FALSE(inHudFont(0x1Fu));
    CHECK_FALSE(inHudFont(0x7Fu));
    CHECK_FALSE(inHudFont(0xE9u));
}

TEST_CASE("every match HUD string is in the HUD font")
{
    using kr::sim::WeaponKind;
    std::vector<std::string> all = everyHudString();
    for (const char* text : {kResultsTitle, kResultsFooter}) {
        all.emplace_back(text);
    }
    for (const char* text : kResultsColumns) {
        all.emplace_back(text);
    }
    for (uint8_t seat = 0; seat < 8; ++seat) {
        all.push_back(seatName(seat, 0));
        all.push_back(wreckedText(seat, 0));
    }
    for (int k = 0; k < kr::sim::kWeaponKinds; ++k) {
        all.push_back(weaponText(static_cast<WeaponKind>(k), 3, 200));
        all.push_back(weaponText(static_cast<WeaponKind>(k), 0, 200));
    }
    all.push_back(formatTimer(10800));
    all.push_back(respawnText(180));
    const std::vector<kr::sim::StandingRow> table{{1, 1, 2, 0}, {0, 2, 0, 1}};
    all.push_back(rankText(table, 0));
    for (const std::string& text : all) {
        CAPTURE(text);
        for (const uint32_t cp : codepoints(text)) {
            CHECK(inHudFont(cp));
        }
    }
}

TEST_CASE("the HUD font is embedded: Lilita One's 28,092 bytes, a TrueType file")
{
    const std::span<const unsigned char> font = embeddedHudFont();
    REQUIRE(font.size() == 28092u);
    CHECK(font[0] == 0x00);
    CHECK(font[1] == 0x01);
    CHECK(font[2] == 0x00);
    CHECK(font[3] == 0x00);
}
} // TEST_SUITE("game/hud-layout")
