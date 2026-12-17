// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A menu page's model, layout, motion and drawing (M6 D24, v1.1). The drawing is immediate mode over the live scene: a
// vignette and a left-side scrim keep the text's contrast whatever the camera shows; the items are rounded translucent
// panels with a stacked soft shadow; the focus is accent fill, a white outline, a 1.05 scale and a bolder label; pages
// slide and fade in (easeOutCubic, 250 ms, 30 ms stagger) and the page that left fades out (180 ms). Every size is a
// 1080p design unit times menuScale. The HUD's font (Lilita One), loaded again here from the same embedded bytes, as
// Hud.cpp is M5's.
#include "game/ui/Menu.hpp"

#include "game/ui/Hud.hpp" // embeddedHudFont

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <raylib.h>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace kr::game {

namespace {

// ---- layout: 1080p design units ----------------------------------------------------------------------------------

constexpr float kLeft = 96.0f; // the column's left edge
constexpr float kRowH = 72.0f, kHomePrimaryH = 104.0f, kPrimaryH = 92.0f, kInfoH = 50.0f, kGap = 14.0f;
constexpr float kValueW = 440.0f, kValueInset = 16.0f; // a choice's box, at the row's right
constexpr float kCardW = 300.0f, kCardGap = 20.0f, kCardLabelH = 52.0f, kCardsMaxW = 1728.0f;
constexpr float kItemText = 38.0f, kSmallText = 28.0f, kHomePrimaryText = 60.0f, kPrimaryText = 52.0f;
constexpr float kLogoText = 132.0f, kTitleText = 64.0f;

// ---- motion ------------------------------------------------------------------------------------------------------

constexpr float kEnterSeconds = 0.25f, kStaggerSeconds = 0.03f, kLeaveSeconds = 0.18f, kFadeSeconds = 0.12f;
constexpr float kFocusRate = 22.0f; // 1 - e^(-22 t): 89% at 100 ms
constexpr float kSlide = 40.0f;     // design units an item slides in from

// ---- colours: one accent for focus and the main action; text on glass or on the accent is >= 4.5:1 ----------------

constexpr Color kInk{242, 242, 250, 255};
constexpr Color kInkDark{22, 18, 38, 255};
constexpr Color kDim{190, 186, 214, 255};
constexpr Color kAccent{255, 198, 58, 255};
constexpr Color kAccentDim{238, 136, 32, 255};
constexpr Color kGlass{14, 18, 42, 190};
constexpr Color kGlassEdge{255, 255, 255, 40};
constexpr Color kScrim{8, 10, 26, 255};
constexpr Color kKeycap{236, 236, 246, 240};
constexpr int kFontPx = 96; // the atlas's glyph size: the logo is drawn not far above it, the rest below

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

// The vignette: clear in the middle, darker to the edges; made square and stretched over the screen, so its circle
// becomes the screen's ellipse. Made once, kept as the font is.
Texture2D vignette()
{
    static const Texture2D texture = [] {
        Image image = GenImageGradientRadial(256, 256, 0.55f, Color{0, 0, 0, 0}, Color{0, 0, 0, 120});
        const Texture2D t = LoadTextureFromImage(image);
        UnloadImage(image);
        SetTextureFilter(t, TEXTURE_FILTER_BILINEAR);
        return t;
    }();
    return texture;
}

float clamp01(float v)
{
    return std::clamp(v, 0.0f, 1.0f);
}

float easeOutCubic(float t)
{
    const float u = 1.0f - clamp01(t);
    return 1.0f - u * u * u;
}

Color fade(Color c, float alpha)
{
    c.a = static_cast<unsigned char>(std::lround(static_cast<float>(c.a) * clamp01(alpha)));
    return c;
}

Rectangle rl(const UiRect& r)
{
    return {r.x, r.y, r.w, r.h};
}

// raylib's roundness is relative to the shorter side: this one gives corners of `radius` pixels.
float roundness(const Rectangle& r, float radius)
{
    const float side = std::min(r.width, r.height);
    return side > 0.0f ? std::min(1.0f, 2.0f * radius / side) : 0.0f;
}

// r grown by `k` about its left edge's middle, then moved dx across.
Rectangle grown(const UiRect& r, float k, float dx)
{
    return {r.x + dx, r.y + r.h * (1.0f - k) / 2.0f, r.w * k, r.h * k};
}

enum class Align : uint8_t { Left, Centre, Right };

struct TextStyle {
    float px;
    Color ink;
    Align align = Align::Left;
    float minPx = 0.0f;  // shrunk to fit the box's width, down to this
    bool shadow = false; // a soft dark drop shadow, for light text over the scene or glass
    bool bold = false;   // drawn twice, a hair apart
};

float textWidth(const std::string& text, float px)
{
    return MeasureTextEx(menuFont(), text.c_str(), px, px / 20.0f).x;
}

// `text` in the box, vertically centred.
void say(const std::string& text, const Rectangle& box, TextStyle st)
{
    const Font font = menuFont();
    float px = std::max(std::round(st.px), 8.0f);
    float width = textWidth(text, px);
    if (width > box.width && st.minPx > 0.0f) {
        px = std::max(std::floor(px * box.width / width), std::round(st.minPx));
        width = textWidth(text, px);
    }
    const float spacing = px / 20.0f;
    const float left = st.align == Align::Left    ? box.x
                       : st.align == Align::Right ? box.x + box.width - width
                                                  : box.x + (box.width - width) / 2.0f;
    const Vector2 at{std::round(left), std::round(box.y + (box.height - px) / 2.0f)};
    if (st.shadow) {
        const float o = std::max(1.0f, std::round(px / 18.0f));
        DrawTextEx(font, text.c_str(), {at.x + o, at.y + o}, px, spacing, fade(Color{0, 0, 0, 170}, st.ink.a / 255.0f));
    }
    DrawTextEx(font, text.c_str(), at, px, spacing, st.ink);
    if (st.bold) {
        DrawTextEx(font, text.c_str(), {at.x + std::max(1.0f, px / 40.0f), at.y}, px, spacing, st.ink);
    }
}

// A rounded panel with a soft shadow (stacked, falling alpha) and a light glass edge.
void panel(const Rectangle& r, float radius, Color fill, float alpha, float s, bool shadow = true)
{
    if (shadow) {
        constexpr std::array<float, 3> kShadow{0.18f, 0.11f, 0.06f};
        for (size_t i = 0; i < kShadow.size(); ++i) {
            const float grow = static_cast<float>(i + 1) * 2.0f * s;
            const Rectangle sh{r.x - grow, r.y + 5.0f * s - grow, r.width + 2.0f * grow, r.height + 2.0f * grow};
            DrawRectangleRounded(sh, roundness(sh, radius + grow), 10, fade(BLACK, kShadow[i] * alpha));
        }
    }
    DrawRectangleRounded(r, roundness(r, radius), 10, fade(fill, alpha));
    DrawRectangleRoundedLinesEx(r, roundness(r, radius), 10, std::max(1.0f, 1.5f * s), fade(kGlassEdge, alpha));
}

// The placeholder colours of card `i`, when its arena has no picture: a sky and a ground.
std::pair<Color, Color> cardColours(int i)
{
    constexpr std::array<std::pair<Color, Color>, 4> kColours{{{{96, 186, 240, 255}, {70, 150, 86, 255}},
                                                               {{250, 140, 60, 255}, {70, 30, 36, 255}},
                                                               {{140, 200, 250, 255}, {44, 74, 140, 255}},
                                                               {{170, 180, 196, 255}, {66, 76, 96, 255}}}};
    return kColours[static_cast<size_t>(i) % kColours.size()];
}

// How far item i has come in: 0 to 1, and its slide in pixels.
std::pair<float, float> entrance(const MenuMotion& motion, int i, float s, bool reduced)
{
    if (reduced) {
        return {clamp01(motion.seconds / kFadeSeconds), 0.0f};
    }
    const float delay = kStaggerSeconds * static_cast<float>(std::clamp(i, 0, 5)); // the stagger stops at 150 ms
    const float e = easeOutCubic((motion.seconds - delay) / kEnterSeconds);
    return {e, (1.0f - e) * kSlide * s};
}

struct ItemDraw {
    float focus = 0.0f, alpha = 1.0f, dx = 0.0f, breath = 0.0f;
};

void drawCards(const MenuItem& item, const MenuLayout& l, const ItemDraw& d, float s, const CardArt& art)
{
    for (size_t c = 0; c < l.cards.size() && c < item.choices.size(); ++c) {
        const bool picked = static_cast<int>(c) == item.choice;
        const Rectangle r = grown(l.cards[c], picked ? 1.0f + 0.05f * d.focus : 1.0f, d.dx);
        const float radius = 14.0f * s, inset = 6.0f * s, labelH = kCardLabelH * s;
        panel(r, radius, kGlass, d.alpha, s);
        const Rectangle image{r.x + inset, r.y + inset, r.width - 2.0f * inset, r.height - labelH - inset};
        const auto alpha = static_cast<uint8_t>(std::lround(255.0f * d.alpha));
        if (!art || !art(static_cast<int>(c), {image.x, image.y, image.width, image.height}, alpha)) {
            const auto [sky, ground] = cardColours(static_cast<int>(c));
            DrawRectangleGradientV(static_cast<int>(image.x), static_cast<int>(image.y), static_cast<int>(image.width),
                                   static_cast<int>(image.height), fade(sky, d.alpha), fade(ground, d.alpha));
            // A low hill on the horizon, so the stand-in reads as a place.
            const float base = image.y + image.height;
            DrawTriangle({image.x, base}, {image.x + image.width, base},
                         {image.x + image.width * 0.62f, image.y + image.height * 0.42f},
                         fade(ColorBrightness(ground, -0.25f), d.alpha));
        }
        if (!picked) {
            DrawRectangleRec(image, fade(Color{0, 0, 0, 90}, d.alpha));
        }
        const Rectangle label{r.x + inset, r.y + r.height - labelH, r.width - 2.0f * inset, labelH - inset};
        if (picked) {
            DrawRectangleRounded(label, roundness(label, 8.0f * s), 8, fade(kAccent, d.alpha));
            DrawRectangleRoundedLinesEx(r, roundness(r, radius), 10, 4.0f * s, fade(kAccent, d.alpha));
        }
        say(item.choices[c], {label.x + 10.0f * s, label.y, label.width - 20.0f * s, label.height},
            {l.smallPx * 1.07f, fade(picked ? kInkDark : kInk, d.alpha), Align::Centre, l.smallPx, !picked, picked});
        if (picked && d.focus > 0.01f) {
            DrawRectangleRoundedLinesEx(r, roundness(r, radius), 10, 3.0f * s, fade(WHITE, d.alpha * d.focus));
        }
    }
}

void drawItem(const MenuItem& item, const UiRect& at, const UiRect& value, const MenuLayout& l, const ItemDraw& d,
              float s, const CardArt& art)
{
    if (item.style == ItemStyle::Cards) {
        drawCards(item, l, d, s, art);
        return;
    }
    if (!item.enabled) { // a line of information: small, on a faint band
        const Rectangle r{at.x + d.dx, at.y, at.w, at.h};
        DrawRectangleRounded(r, roundness(r, 10.0f * s), 8, fade(Color{14, 18, 42, 120}, d.alpha));
        const float pad = 18.0f * s;
        const bool licence = !item.choices.empty();
        const float labelW = licence ? value.x - at.x - 2.0f * pad : at.w - 2.0f * pad;
        say(item.label, {r.x + pad, r.y, labelW, r.height},
            {l.smallPx, fade(kInk, d.alpha), Align::Left, l.smallPx * 0.8f, true});
        if (licence) {
            say(item.choices.front(), {value.x + d.dx, r.y, value.w - pad, r.height},
                {l.smallPx, fade(kDim, d.alpha), Align::Right, l.smallPx * 0.8f, true});
        }
        return;
    }
    const bool primary = item.style == ItemStyle::Primary;
    const float f = d.focus;
    const Rectangle r = grown(at, 1.0f + 0.05f * f + d.breath, d.dx);
    const float k = r.height / at.h; // the scale, for what sits inside
    const float radius = (primary ? 18.0f : 14.0f) * s * k;
    const Color rest = primary ? kAccentDim : kGlass;
    panel(r, radius, ColorLerp(rest, kAccent, f), d.alpha, s);
    if (f > 0.01f) {
        DrawRectangleRoundedLinesEx(r, roundness(r, radius), 10, 3.0f * s, fade(WHITE, d.alpha * f));
        const Rectangle bar{r.x + 10.0f * s, r.y + r.height * 0.22f, 6.0f * s, r.height * 0.56f};
        DrawRectangleRounded(bar, 1.0f, 6, fade(kInkDark, d.alpha * f)); // a marker, so focus is not colour alone
    }
    const Color ink = fade(primary ? kInkDark : ColorLerp(kInk, kInkDark, f), d.alpha);
    const bool light = !primary && f < 0.5f;
    const float px = (primary ? l.primaryPx : l.itemPx) * k;
    const float pad = 28.0f * s * k;
    const bool hasValue = value.w > 0.0f;
    const float valueLeft = hasValue ? r.x + (value.x - at.x) * k : r.x + r.width;
    say(item.label, {r.x + pad, r.y, valueLeft - r.x - 2.0f * pad, r.height},
        {px, ink, Align::Left, l.smallPx, light, f > 0.5f});
    if (!hasValue) {
        return;
    }
    const Rectangle box{valueLeft, r.y + (value.y - at.y) * k, value.w * k, value.h * k};
    DrawRectangleRounded(box, roundness(box, 10.0f * s), 8, fade(Color{0, 0, 0, 70}, d.alpha));
    const std::string& shown =
        item.choices[static_cast<size_t>(std::clamp(item.choice, 0, static_cast<int>(item.choices.size()) - 1))];
    const float arrowW = 36.0f * s * k, valuePx = l.itemPx * 0.9f * k;
    if (item.choices.size() > 1) { // arrows only where Left and Right have something to cycle
        say("<", {box.x, box.y, arrowW, box.height}, {valuePx, ink, Align::Centre, 0.0f, light});
        say(">", {box.x + box.width - arrowW, box.y, arrowW, box.height}, {valuePx, ink, Align::Centre, 0.0f, light});
        say(shown, {box.x + arrowW, box.y, box.width - 2.0f * arrowW, box.height},
            {valuePx, ink, Align::Centre, l.smallPx, light});
    } else { // a text field
        say(shown, {box.x + 16.0f * s, box.y, box.width - 32.0f * s, box.height},
            {valuePx, ink, Align::Left, l.smallPx, light});
    }
}

void drawTitle(const Menu& m, const MenuLayout& l, float alpha, float dx, float s, float seconds, bool reduced)
{
    const Rectangle r{l.title.x + dx, l.title.y, l.title.w, l.title.h};
    if (m.home) {
        const float bob = reduced ? 0.0f : 3.0f * s * std::sin(seconds * 1.6f);
        const Rectangle at{r.x, r.y + bob, r.width, r.height};
        const float o = 5.0f * s; // a chunky dark outline, then the logo
        for (const auto& [ox, oy] : std::array<std::pair<float, float>, 8>{
                 {{-o, 0}, {o, 0}, {0, -o}, {0, o}, {-o, -o}, {o, -o}, {-o, o}, {o, o + 3.0f * s}}}) {
            say(m.title, {at.x + ox, at.y + oy, at.width, at.height}, {l.titlePx, fade(kInkDark, alpha)});
        }
        say(m.title, at, {l.titlePx, fade(kAccent, alpha)});
        return;
    }
    say(m.title, {r.x, r.y, r.width, r.height - 12.0f * s}, {l.titlePx, fade(kInk, alpha), Align::Left, 0.0f, true});
    DrawRectangleRounded({r.x, r.y + r.height - 10.0f * s, 84.0f * s, 7.0f * s}, 1.0f, 6, fade(kAccent, alpha));
}

void drawPage(const Menu& m, const MenuLayout& l, const std::vector<float>& focus, float alpha, float s,
              const MenuMotion& motion, bool leaving, bool reduced, const CardArt& art)
{
    const float leaveT = clamp01(motion.leavingSeconds / kLeaveSeconds);
    const auto [titleIn, titleDx] = entrance(motion, 0, s, reduced);
    const float pageDx = leaving && !reduced ? -32.0f * s * leaveT : 0.0f;
    drawTitle(m, l, alpha * (leaving ? 1.0f : titleIn), leaving ? pageDx : titleDx, s, motion.seconds, reduced);
    for (size_t i = 0; i < m.items.size() && i < l.items.size(); ++i) {
        ItemDraw d;
        d.focus = i < focus.size() ? focus[i] : 0.0f;
        if (leaving) {
            d.alpha = alpha;
            d.dx = pageDx;
        } else {
            const auto [in, dx] = entrance(motion, static_cast<int>(i) + 1, s, reduced);
            d.alpha = alpha * in;
            d.dx = dx;
            if (!reduced) { // the focused item breathes: 2 s a breath, 1.2% of its size
                d.breath = 0.012f * d.focus * std::sin(motion.seconds * 3.14159265f);
            }
        }
        drawItem(m.items[i], l.items[i], l.values[i], l, d, s, art);
    }
}

void drawChip(const MenuLayout& l, const MenuChrome& c, float s)
{
    const Rectangle r = rl(l.profileChip);
    panel(r, 22.0f * s, kGlass, 1.0f, s);
    const float radius = r.height / 2.0f - 12.0f * s;
    const Vector2 centre{r.x + 12.0f * s + radius, r.y + r.height / 2.0f};
    DrawCircleV(centre, radius, kAccent);
    DrawCircleLinesV(centre, radius, WHITE);
    say(std::to_string(c.level), {centre.x - radius, centre.y - radius, 2.0f * radius, 2.0f * radius},
        {l.itemPx, kInkDark, Align::Centre, 0.0f, false, true});
    const float x = centre.x + radius + 18.0f * s, w = r.x + r.width - x - 18.0f * s;
    say(c.player, {x, r.y + 8.0f * s, w, r.height * 0.5f - 4.0f * s},
        {l.itemPx * 0.9f, kInk, Align::Left, l.smallPx, true});
    const Rectangle track{x, r.y + r.height * 0.64f, w * 0.46f, 12.0f * s};
    DrawRectangleRounded(track, 1.0f, 6, Color{0, 0, 0, 110});
    DrawRectangleRounded({track.x, track.y, std::max(track.height, track.width * clamp01(c.xp)), track.height}, 1.0f, 6,
                         kAccent);
    const float textX = track.x + track.width + 12.0f * s;
    say(c.xpText, {textX, r.y + r.height * 0.5f, r.x + r.width - textX - 14.0f * s, r.height * 0.5f - 6.0f * s},
        {l.smallPx, kDim, Align::Left, l.smallPx * 0.9f, true});
}

float keycapWidth(const std::string& glyph, float h, float px, bool gamepad)
{
    return gamepad && glyph.size() == 1 ? h : std::max(textWidth(glyph, px) + h * 0.5f, h);
}

struct Prompt {
    std::vector<std::string> glyphs; // keycaps, or the pad's buttons
    std::string label;
};

std::vector<Prompt> prompts(const Menu& m, const MenuChrome& c)
{
    const bool pad = c.gamepad;
    const std::string back = pad ? "B" : "Esc";
    if (c.binding) {
        return {{{}, "Press a key to bind it"}, {{back}, "Cancel"}};
    }
    if (c.typing) {
        return {{{pad ? "A" : "Enter"}, "Done"}, {{back}, "Cancel"}};
    }
    std::vector<Prompt> out;
    if (m.focus >= 0 && static_cast<size_t>(m.focus) < m.items.size()) {
        const MenuItem& item = m.items[static_cast<size_t>(m.focus)];
        if (item.enabled && item.choices.size() > 1) {
            out.push_back({{"<", ">"}, "Change"});
        }
    }
    out.push_back({pad ? std::vector<std::string>{"A"} : std::vector<std::string>{"Enter", "Space"}, "Select"});
    if (!m.home) {
        out.push_back({{back}, "Back"});
    }
    return out;
}

void drawPrompts(const Menu& m, const MenuLayout& l, const MenuChrome& c, float s)
{
    const std::vector<Prompt> list = prompts(m, c);
    const float h = l.promptBar.h, capH = h - 12.0f * s, px = l.smallPx, pad = 14.0f * s;
    // Measured first, so the glass behind fits what it holds.
    float width = pad;
    for (const Prompt& p : list) {
        for (const std::string& g : p.glyphs) {
            width += keycapWidth(g, capH, px, c.gamepad && g != "<" && g != ">") + 6.0f * s;
        }
        width += textWidth(p.label, px) + 30.0f * s;
    }
    const Rectangle bar{l.promptBar.x, l.promptBar.y, std::min(width, l.promptBar.w), h};
    panel(bar, h / 2.0f, kGlass, 1.0f, s, false);
    float x = bar.x + pad;
    const float y = bar.y + (h - capH) / 2.0f;
    for (const Prompt& p : list) {
        for (const std::string& g : p.glyphs) {
            x += drawKeycap(g, x, y, capH, px, c.gamepad && g != "<" && g != ">") + 6.0f * s;
        }
        const float w = textWidth(p.label, px);
        say(p.label, {x + 4.0f * s, bar.y, w + 4.0f * s, h}, {px, kInk, Align::Left, 0.0f, true});
        x += w + 30.0f * s;
    }
}

// Which part of item k the point is on: a Cards item's card (-1 between cards); on a choice row, its value's left half
// (0), its right half (1) or elsewhere (2); 0 for anything else.
int partAt(const Menu& m, const MenuLayout& l, int k, float x, float y)
{
    const MenuItem& item = m.items[static_cast<size_t>(k)];
    if (item.style == ItemStyle::Cards) {
        for (size_t c = 0; c < l.cards.size(); ++c) {
            const UiRect& r = l.cards[c];
            if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) {
                return static_cast<int>(c);
            }
        }
        return -1;
    }
    if (item.choices.size() > 1) {
        const UiRect& v = l.values[static_cast<size_t>(k)];
        if (x >= v.x && x < v.x + v.w && y >= v.y && y < v.y + v.h) {
            return x < v.x + v.w / 2.0f ? 0 : 1;
        }
        return 2;
    }
    return 0;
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

float menuScale(int screenW, int screenH)
{
    return std::max(std::min(static_cast<float>(screenW) / 1920.0f, static_cast<float>(screenH) / 1080.0f), 0.01f);
}

MenuLayout layoutMenu(const Menu& m, int screenW, int screenH, float s)
{
    MenuLayout l;
    const auto rect = [s](float x, float y, float w, float h) { return UiRect{x * s, y * s, w * s, h * s}; };
    const auto any = [&m](auto pred) { return std::ranges::any_of(m.items, pred); };
    const bool info = any([](const MenuItem& i) { return !i.enabled; });
    const bool choices =
        any([](const MenuItem& i) { return i.enabled && !i.choices.empty() && i.style != ItemStyle::Cards; });
    const float colW = m.home ? 620.0f : info ? 1100.0f : choices ? 940.0f : 620.0f;

    l.titlePx = (m.home ? kLogoText : kTitleText) * s;
    l.itemPx = kItemText * s;
    l.primaryPx = (m.home ? kHomePrimaryText : kPrimaryText) * s;
    l.smallPx = kSmallText * s;
    l.profileChip = rect(48.0f, 36.0f, 540.0f, 96.0f);
    l.title = rect(kLeft, 156.0f, 900.0f, m.home ? 150.0f : 84.0f);
    const float bottom = static_cast<float>(screenH) / s; // the screen's height in design units
    l.promptBar = rect(48.0f, bottom - 40.0f - 56.0f, 1200.0f, 56.0f);

    float y = m.home ? 340.0f : 268.0f, right = colW;
    for (size_t i = 0; i < m.items.size(); ++i) {
        const MenuItem& item = m.items[i];
        if (item.style == ItemStyle::Cards) {
            const float n = static_cast<float>(std::max<size_t>(item.choices.size(), 1));
            const float cardW = std::min(kCardW, (kCardsMaxW - kCardGap * (n - 1.0f)) / n);
            const float cardH = cardW * 9.0f / 16.0f + kCardLabelH;
            for (size_t c = 0; c < item.choices.size(); ++c) {
                l.cards.push_back(rect(kLeft + static_cast<float>(c) * (cardW + kCardGap), y, cardW, cardH));
            }
            const float rowW = n * cardW + (n - 1.0f) * kCardGap;
            l.items.push_back(rect(kLeft, y, rowW, cardH));
            l.values.push_back({});
            right = std::max(right, rowW);
            y += cardH + 24.0f;
            continue;
        }
        const float h = !item.enabled                      ? kInfoH
                        : item.style == ItemStyle::Primary ? (m.home ? kHomePrimaryH : kPrimaryH)
                                                           : kRowH;
        l.items.push_back(rect(kLeft, y, colW, h));
        l.values.push_back(item.choices.empty()
                               ? UiRect{}
                               : rect(kLeft + colW - kValueInset - kValueW, y + (item.enabled ? 8.0f : 0.0f), kValueW,
                                      h - (item.enabled ? 16.0f : 0.0f)));
        const bool tight = !item.enabled && i + 1 < m.items.size() && !m.items[i + 1].enabled; // info lines pack close
        y += h + (tight ? 4.0f : kGap);
    }
    l.panel = rect(0.0f, 0.0f, std::min(kLeft + right + 96.0f, static_cast<float>(screenW) / s), bottom);
    return l;
}

int hitItem(const MenuLayout& layout, float x, float y)
{
    for (size_t i = 0; i < layout.items.size(); ++i) {
        const UiRect& r = layout.items[i];
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

MenuOutcome point(Menu& m, const MenuLayout& layout, const Pointer& p, PointerState& state)
{
    const int hit = hitItem(layout, p.x, p.y);
    const bool usable =
        hit >= 0 && static_cast<size_t>(hit) < m.items.size() && m.items[static_cast<size_t>(hit)].enabled;
    const int part = usable ? partAt(m, layout, hit, p.x, p.y) : -1;
    MenuOutcome out = MenuOutcome::None;
    if (p.moved && usable && hit != m.focus) {
        m.focus = hit;
        out = MenuOutcome::Moved;
    }
    if (p.down && !state.wasDown) {
        state.item = usable ? hit : -1;
        state.part = part;
    } else if (!p.down && state.wasDown) {
        if (usable && hit == state.item && part == state.part) {
            if (m.focus != hit) {
                m.focus = hit;
                out = MenuOutcome::Moved;
            }
            MenuItem& item = m.items[static_cast<size_t>(hit)];
            if (item.style == ItemStyle::Cards) {
                if (part >= 0 && part != item.choice) {
                    item.choice = part;
                    out = MenuOutcome::Changed;
                }
            } else if (item.choices.size() > 1 && part < 2) {
                out = navigate(m, part == 0 ? MenuNav::Left : MenuNav::Right);
            } else { // a plain item, a text field, or a choice row off its value (the controls' rows arm a binding)
                out = navigate(m, MenuNav::Select);
            }
        }
        state.item = -1;
    }
    state.wasDown = p.down;
    return out;
}

void stepMotion(MenuMotion& motion, const Menu& m, float dtSeconds)
{
    motion.seconds += dtSeconds;
    motion.leavingSeconds += dtSeconds;
    motion.focus.resize(m.items.size(), 0.0f);
    const float k = 1.0f - std::exp(-kFocusRate * dtSeconds);
    for (size_t i = 0; i < motion.focus.size(); ++i) {
        const bool focused = static_cast<int>(i) == m.focus && m.items[i].enabled;
        motion.focus[i] += ((focused ? 1.0f : 0.0f) - motion.focus[i]) * k;
    }
}

void changePage(MenuMotion& motion, const Menu& old, const MenuLayout& oldLayout)
{
    motion.leaving = old;
    motion.leavingLayout = oldLayout;
    motion.leavingFocus = std::move(motion.focus);
    motion.leavingSeconds = 0.0f;
    motion.seconds = 0.0f;
    motion.focus.clear();
}

Color rlColor(Rgba8 c)
{
    return {c.r, c.g, c.b, c.a};
}

void drawUiPanel(const UiRect& r, float radius, Rgba8 fill, float scale, bool shadow)
{
    panel(rl(r), radius, rlColor(fill), 1.0f, scale, shadow);
}

void drawUiText(const std::string& text, const UiRect& box, float px, Rgba8 ink, TextAlign align, bool shadow,
                bool bold, float minPx)
{
    const Align a = align == TextAlign::Left ? Align::Left : align == TextAlign::Right ? Align::Right : Align::Centre;
    say(text, rl(box), {px, rlColor(ink), a, minPx, shadow, bold});
}

float uiTextWidth(const std::string& text, float px)
{
    return textWidth(text, std::max(std::round(px), 8.0f));
}

float drawKeycap(const std::string& glyph, float x, float y, float h, float px, bool gamepad)
{
    if (gamepad && glyph.size() == 1) { // a face button: a disc with its letter
        DrawCircleV({x + h / 2.0f, y + h / 2.0f}, h / 2.0f, kKeycap);
        say(glyph, {x, y, h, h}, {px, kInkDark, Align::Centre});
        return h;
    }
    const float lip = std::max(2.0f, h / 9.0f); // the key's lower lip
    const float w = keycapWidth(glyph, h, px, false);
    const Rectangle cap{x, y, w, h};
    DrawRectangleRounded(cap, roundness(cap, h * 0.18f), 8, kKeycap);
    DrawRectangleRounded({cap.x, cap.y + cap.height - lip, cap.width, lip}, 1.0f, 4, Color{150, 150, 170, 255});
    say(glyph, cap, {px, kInkDark, Align::Centre});
    return w;
}

void drawMenu(const Menu& m, const MenuLayout& layout, const MenuMotion& motion, const MenuChrome& chrome,
              const CardArt& art)
{
    const int w = GetScreenWidth(), h = GetScreenHeight();
    const float s = layout.smallPx / kSmallText;
    const Texture2D v = vignette();
    DrawTexturePro(v, {0.0f, 0.0f, static_cast<float>(v.width), static_cast<float>(v.height)},
                   {0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h)}, {0.0f, 0.0f}, 0.0f, WHITE);
    const Rectangle scrim = rl(layout.panel);
    DrawRectangleGradientH(0, 0, static_cast<int>(scrim.width), h, fade(kScrim, 0.80f), fade(kScrim, 0.0f));

    const bool reduced = chrome.reducedMotion;
    if (motion.leavingSeconds < kLeaveSeconds) {
        const float t = motion.leavingSeconds / kLeaveSeconds;
        drawPage(motion.leaving, motion.leavingLayout, motion.leavingFocus, 1.0f - t * t, s, motion, true, reduced,
                 art);
    }
    drawPage(m, layout, motion.focus, 1.0f, s, motion, false, reduced, art);
    drawChip(layout, chrome, s);
    drawPrompts(m, layout, chrome, s);
}

void drawMenuText(const std::string& text, UiRect box, float px, MenuTone tone, int align)
{
    constexpr std::array<Color, 4> kTones{kInk, kDim, kAccent, kInkDark};
    say(text, rl(box),
        {px, kTones[static_cast<size_t>(tone)],
         align < 0   ? Align::Left
         : align > 0 ? Align::Right
                     : Align::Centre,
         px * 0.7f, tone != MenuTone::Dark});
}

void drawMenuPanel(UiRect r, float radius, float uiScale, bool accent)
{
    panel(rl(r), radius, accent ? kAccent : kGlass, 1.0f, uiScale);
}

} // namespace kr::game
