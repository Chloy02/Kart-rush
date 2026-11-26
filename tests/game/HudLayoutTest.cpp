// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The HUD's layout and strings, which need no window (and no raylib: rule P6).
#include "game/ui/HudLayout.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <string>
#include <string_view>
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
    std::vector<std::string> all{kHudTitle,       kHudJoining,          formatFps(144),   formatPing(-1),
                                 formatPing(120), statusText(144, 120), statusText(0, -1)};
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

TEST_CASE("the pause overlay lists the controls and not fire")
{
    CHECK(std::string_view(kPauseLines[0].text) == "PAUSED");
    CHECK(std::string_view(kPauseLines[1].text) == "Esc - resume");
    CHECK(std::string_view(kPauseLines[2].text) == "Q - quit");
    CHECK(std::string_view(kPauseLines[3].text).find("F11 fullscreen") != std::string_view::npos);
    CHECK(std::string_view(kPauseLines[3].text).find("F12 screenshot") != std::string_view::npos);
    CHECK(std::string_view(kPauseLines[4].text).find("Gamepad: left stick steer") != std::string_view::npos);
    for (const PauseLine& line : kPauseLines) {
        CHECK(std::string_view(line.text).find("ire") == std::string_view::npos); // no "Fire" (D3)
    }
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
} // TEST_SUITE("game/hud-layout")
