// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A menu page (M6 D24) as a pure model: a title and items, some with choices that Left and Right cycle. Driven by the
// keyboard, the pad and (v1.1) the mouse, so tests drive it without a window. v1.1 adds the layout, which is the one
// source of the rectangles that are drawn and hit-tested, and the motion (the page's entrance, the focus easing).
// drawMenu, in Menu.cpp, is the only part that uses raylib (rule P6).
#pragma once

#include "game/ui/HudLayout.hpp" // UiRect

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace kr::game {

enum class MenuNav : uint8_t { None, Up, Down, Left, Right, Select, Back };

// How an item is drawn (v1.1). Row: a glass panel with its label, and its choice on the right (one choice only: a text
// field); Primary: the page's main action, bigger and in the accent colour; Cards: its choices as a row of cards (the
// PLAY page's arenas). A disabled item is a line of information (the credits), drawn small and never focused.
enum class ItemStyle : uint8_t { Row, Primary, Cards };

struct MenuItem {
    std::string label;
    std::vector<std::string> choices; // empty: a plain item, which Select activates
    int choice = 0;                   // the index into choices
    bool enabled = true;
    ItemStyle style = ItemStyle::Row;
};

struct Menu {
    std::string title;
    std::vector<MenuItem> items;
    int focus = 0;     // the index into items
    bool home = false; // the title page: its title is drawn as the logo
};

// None: nothing happened. Moved: the focus changed. Changed: the focused item's choice changed. Selected: Select on the
// focused item. Back: Back.
enum class MenuOutcome : uint8_t { None, Moved, Changed, Selected, Back };

// Up and Down move the focus, wrapping and skipping disabled items; Left and Right cycle the focused item's choices,
// wrapping.
[[nodiscard]] MenuOutcome navigate(Menu& m, MenuNav nav);

// ---- v1.1: the layout --------------------------------------------------------------------------------------------

// The menus' scale: 1 at 1920 x 1080, by the window's height (or its width, if that is the tighter: a narrow window
// still fits). Every size below is in 1080p units times this.
[[nodiscard]] float menuScale(int screenW, int screenH);

struct MenuLayout {
    std::vector<UiRect> items;  // one per item: where it is drawn and where the mouse finds it; a Cards item's spans
                                // its cards
    std::vector<UiRect> values; // one per item: the box its choice shows in, at the row's right; 0 x 0 for a plain
                                // item and a Cards one. For the mouse, its left half is Left and its right half Right
    std::vector<UiRect> cards;  // the Cards item's cards, one per choice; none on a page without one
    UiRect panel{};             // the menu's column, behind which the scene is darkened so the text keeps its contrast
    UiRect title{};             // the logo on the title page, the page's name on the others
    UiRect profileChip{};       // the player's name, level and XP, top left
    UiRect promptBar{};         // the controls' prompts, bottom left
    // Text sizes, in pixels: none is under 26 at 1080p.
    float titlePx = 0.0f, itemPx = 0.0f, primaryPx = 0.0f, smallPx = 0.0f;
};

// `m` on a screen of that size at `uiScale` (menuScale's): a left column under the profile chip and the title, with
// the prompt bar at the bottom.
[[nodiscard]] MenuLayout layoutMenu(const Menu& m, int screenW, int screenH, float uiScale);
// The item whose rectangle holds the point, or -1.
[[nodiscard]] int hitItem(const MenuLayout& layout, float x, float y);

// ---- v1.1: the mouse ---------------------------------------------------------------------------------------------

// One frame of the mouse, in the layout's pixels. moved: since the previous frame; down: the left button is held.
struct Pointer {
    float x = 0.0f, y = 0.0f;
    bool moved = false, down = false;
};
// What the left button went down on, until it comes up.
struct PointerState {
    int item = -1, part = -1; // the item and its part: a card; a value's left (0) or right (1) half, or elsewhere (2)
    bool wasDown = false;
};

// The mouse on `m`, laid out as `layout`. Hovering an enabled item focuses it, but only when the mouse moved, so a
// resting cursor never fights the keys (Moved). A click acts on release over the same item and part it went down on:
// a card picks its choice (Changed), a value's left half is Left and its right half Right (Changed), and anywhere else
// on an item is Select (Selected: the controls' rows arm a binding, a text field edits). Released elsewhere, nothing.
[[nodiscard]] MenuOutcome point(Menu& m, const MenuLayout& layout, const Pointer& p, PointerState& state);

// ---- v1.1: the motion and the drawing ----------------------------------------------------------------------------

struct MenuMotion {
    float seconds = 0.0f;     // since the page came: its entrance (250 ms, items staggered)
    std::vector<float> focus; // per item, 0 to 1: eased towards 1 on the focused item, 0 on the rest (about 100 ms)
    // The page that went: it fades and slides out over 180 ms, as it was, while the new one comes in.
    Menu leaving;
    MenuLayout leavingLayout;
    std::vector<float> leavingFocus;
    float leavingSeconds = 1.0f;
};
// One frame: the clocks run on by dt and each item's focus eases. Nothing here holds input back.
void stepMotion(MenuMotion& motion, const Menu& m, float dtSeconds);
// A new page came: `old`, laid out as `oldLayout`, leaves, and the entrance starts again.
void changePage(MenuMotion& motion, const Menu& old, const MenuLayout& oldLayout);

// What drawMenu shows besides the page.
struct MenuChrome {
    std::string player;         // the profile chip's name
    int level = 1;              // and level
    float xp = 0.0f;            // the way to the next level, 0 to 1
    std::string xpText;         // "40 / 200 XP"
    bool gamepad = false;       // the prompts show the pad's buttons, else the keyboard's keys
    bool typing = false;        // a text field has the keys: Enter is done, Esc cancels
    bool binding = false;       // a key is being bound
    bool reducedMotion = false; // no slides, no breathing: plain fades
};

// Paints card `card`'s picture into `where` at `alpha`; false if it has none, and drawMenu paints a coloured stand-in.
using CardArt = std::function<bool(int card, UiRect where, uint8_t alpha)>;

// The page over the scene: a vignette and a darkened left side, the profile chip, the title, the items as glass panels
// (the focused one filled with the accent, outlined, larger and bolder, so the focus is never colour alone), the cards
// and the prompts, with the motion's entrance and the page that left.
void drawMenu(const Menu& m, const MenuLayout& layout, const MenuMotion& motion, const MenuChrome& chrome,
              const CardArt& art = {});

// ---- v1.2: the menus' look, shared with the match's HUD and its menus (Hud.cpp, PracticeScreen) -----------------

enum class TextAlign : uint8_t { Left, Centre, Right };
inline constexpr Rgba8 kUiInk{242, 242, 250, 255}, kUiInkDark{22, 18, 38, 255}, kUiDim{190, 186, 214, 255};
inline constexpr Rgba8 kUiAccent{255, 198, 58, 255};
// A rounded panel with the menus' soft shadow and glass edge; scale is menuScale's.
void drawUiPanel(const UiRect& r, float radius, Rgba8 fill, float scale, bool shadow = true);
// Text in the menus' font, vertically centred in the box; shrunk to fit its width, down to minPx when that is set.
void drawUiText(const std::string& text, const UiRect& box, float px, Rgba8 ink, TextAlign align = TextAlign::Left,
                bool shadow = false, bool bold = false, float minPx = 0.0f);
[[nodiscard]] float uiTextWidth(const std::string& text, float px);
// A key's cap ("Space"), or with `gamepad` a face button's disc (one letter): h tall at x, y; returns its width.
float drawKeycap(const std::string& glyph, float x, float y, float h, float px, bool gamepad);

// ---- v1.2 (the online screens): Menu's look for what a screen draws beside its page --------------------------------

enum class MenuTone : uint8_t { Ink, Dim, Accent, Dark };
// `text` in `box`, vertically centred: align -1 left, 0 centred, 1 right; shrunk to fit the box's width down to 70%.
// The light tones get the menus' soft drop shadow.
void drawMenuText(const std::string& text, UiRect box, float px, MenuTone tone, int align = -1);
// The menus' rounded glass panel, with their soft shadow and edge, or filled with the accent; radius in pixels.
void drawMenuPanel(UiRect r, float radius, float uiScale, bool accent = false);

} // namespace kr::game
