// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A menu page's model and its drawing (M6 D24). The drawing follows the HUD's look: an opaque panel on HillRush's
// logical 1280 x 720 screen (HudLayout's uiScale), in the HUD's font. Hud.cpp is not touched (it is M5's), so the font
// is loaded again here, from the same embedded bytes.
#include "game/ui/Menu.hpp"

#include "game/ui/Hud.hpp"       // embeddedHudFont
#include "game/ui/HudLayout.hpp" // uiScale, kHudPanelColor, inHudFont

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <raylib.h>
#include <span>
#include <string>
#include <vector>

namespace kr::game {

namespace {

constexpr Color kPanel{kHudPanelColor.r, kHudPanelColor.g, kHudPanelColor.b, kHudPanelColor.a};
constexpr Color kFocusRow{58, 50, 92, 255};
constexpr Color kInk{240, 240, 250, 255};
constexpr Color kDim{150, 146, 172, 255};
constexpr Color kGold{255, 208, 84, 255};

// Logical units: the panel's width, its padding, the title's band, an item's row and the hint's; text sizes.
constexpr float kPanelW = 640.0f, kPad = 16.0f, kTitleH = 72.0f, kRowH = 44.0f, kHintH = 32.0f;
constexpr float kTitleSize = 40.0f, kItemSize = 24.0f, kHintSize = 16.0f;
constexpr int kFontPx = 64; // the atlas's glyph size, as the HUD's
constexpr const char* kHint = "Arrows / stick: move · Enter / A: select · Esc / B: back";

// The HUD's font, loaded on the first draw and kept for the process's life (the GL context's end frees its texture);
// raylib's own font if it does not load. shortcut: one window per process, as App has; a second window would need the
// font loaded again (an init/shutdown pair in Menu.hpp, as the HUD's).
Font menuFont()
{
    static const Font font = [] {
        std::vector<int> codepoints;
        for (int cp = 0; cp < 0x100; ++cp) {
            if (inHudFont(static_cast<uint32_t>(cp))) {
                codepoints.push_back(cp);
            }
        }
        const std::span<const unsigned char> bytes = embeddedHudFont();
        Font f = LoadFontFromMemory(".ttf", bytes.data(), static_cast<int>(bytes.size()), kFontPx, codepoints.data(),
                                    static_cast<int>(codepoints.size()));
        if (f.texture.id != GetFontDefault().texture.id) {
            GenTextureMipmaps(&f.texture); // drawn at many sizes below the atlas's
            SetTextureFilter(f.texture, TEXTURE_FILTER_TRILINEAR);
        }
        return f;
    }();
    return font;
}

enum class Align : uint8_t { Left, Centre, Right };

// `text` at `size` logical units, aligned in the row [x, x + w) whose top is y and height h (pixels).
void say(const std::string& text, float x, float y, float w, float h, float size, float scale, Align align, Color ink)
{
    const Font font = menuFont();
    const float px = std::max(std::round(size * scale), 10.0f);
    const float spacing = px / 20.0f;
    const float width = MeasureTextEx(font, text.c_str(), px, spacing).x;
    const float left = align == Align::Left ? x : align == Align::Right ? x + w - width : x + (w - width) / 2.0f;
    DrawTextEx(font, text.c_str(), {std::round(left), std::round(y + (h - px) / 2.0f)}, px, spacing, ink);
}

int px(float v)
{
    return static_cast<int>(std::lround(v));
}

} // namespace

MenuOutcome navigate(Menu& m, MenuNav nav)
{
    const int n = static_cast<int>(m.items.size());
    if (nav == MenuNav::Back) {
        return MenuOutcome::Back;
    }
    if (n == 0) {
        return MenuOutcome::None;
    }
    const int focus = std::clamp(m.focus, 0, n - 1);
    MenuItem& item = m.items[static_cast<size_t>(focus)];
    switch (nav) {
    case MenuNav::Up:
    case MenuNav::Down: {
        const int step = nav == MenuNav::Down ? 1 : n - 1; // n - 1: one back, modulo n
        for (int i = (focus + step) % n; i != focus; i = (i + step) % n) {
            if (m.items[static_cast<size_t>(i)].enabled) {
                m.focus = i;
                return MenuOutcome::Moved;
            }
        }
        return MenuOutcome::None;
    }
    case MenuNav::Left:
    case MenuNav::Right: {
        const int count = static_cast<int>(item.choices.size());
        if (!item.enabled || count < 2) {
            return MenuOutcome::None;
        }
        item.choice = (std::clamp(item.choice, 0, count - 1) + (nav == MenuNav::Right ? 1 : count - 1)) % count;
        return MenuOutcome::Changed;
    }
    case MenuNav::Select:
        return item.enabled ? MenuOutcome::Selected : MenuOutcome::None;
    case MenuNav::None:
    case MenuNav::Back:
        break;
    }
    return MenuOutcome::None;
}

void drawMenu(const Menu& m, int screenWidth, int screenHeight)
{
    const float s = uiScale(screenWidth, screenHeight);
    const float w = kPanelW * s;
    const float h = (2.0f * kPad + kTitleH + kRowH * static_cast<float>(m.items.size()) + kHintH) * s;
    const float x = (static_cast<float>(screenWidth) - w) / 2.0f;
    const float y = (static_cast<float>(screenHeight) - h) / 2.0f;
    DrawRectangle(px(x), px(y), px(w), px(h), kPanel);
    say(m.title, x, y + kPad * s, w, kTitleH * s, kTitleSize, s, Align::Centre, kGold);

    const float inset = 14.0f * s;
    for (size_t i = 0; i < m.items.size(); ++i) {
        const MenuItem& item = m.items[i];
        const float rowX = x + kPad * s, rowW = w - 2.0f * kPad * s;
        const float rowY = y + (kPad + kTitleH + kRowH * static_cast<float>(i)) * s;
        const bool focused = item.enabled && static_cast<int>(i) == m.focus;
        if (focused) {
            DrawRectangle(px(rowX), px(rowY), px(rowW), px(kRowH * s), kFocusRow);
            DrawRectangle(px(rowX), px(rowY), px(4.0f * s), px(kRowH * s), kGold);
        }
        const Color ink = !item.enabled ? kDim : focused ? kGold : kInk;
        say(item.label, rowX + inset, rowY, rowW - 2.0f * inset, kRowH * s, kItemSize, s, Align::Left, ink);
        if (!item.choices.empty()) {
            const std::string& choice = item.choices[static_cast<size_t>(
                std::clamp(item.choice, 0, static_cast<int>(item.choices.size()) - 1))];
            // Arrows only where Left and Right have something to cycle.
            const std::string shown = item.choices.size() > 1 ? "< " + choice + " >" : choice;
            say(shown, rowX + inset, rowY, rowW - 2.0f * inset, kRowH * s, kItemSize, s, Align::Right, ink);
        }
    }
    say(kHint, x, y + h - (kPad + kHintH) * s, w, kHintH * s, kHintSize, s, Align::Centre, kDim);
}

} // namespace kr::game
