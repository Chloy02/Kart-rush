// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The menus' flow (M6 D24, v1.1): the title's entries, the PLAY page's setup, the ONLINE page, the garage's locks
// (D23), rebinding (D20), the text fields (the name, D25, and the join address), the mouse, and Back from every page to
// the title.
#include "game/ui/MenuFlow.hpp"

#include "sim/world/Arenas.hpp"

#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <string>
#include <variant>

using kr::game::ApplySettings;
using kr::game::Bindable;
using kr::game::defaultBindings;
using kr::game::EquipLook;
using kr::game::KartLook;
using kr::game::KeyCode;
using kr::game::MenuFlow;
using kr::game::MenuNav;
using kr::game::MenuPage;
using kr::game::MenuStep;
using kr::game::Profile;
using kr::game::Settings;
using kr::game::SfxId;
using kr::game::StartPractice;

namespace {

// raylib's key codes, written out because tests may not include raylib (rule P6).
constexpr KeyCode kKeyW = 87, kKeyS = 83, kKeyI = 73, kKeyP = 80, kKeyQ = 81, kKeyEscape = 256, kKeyEnter = 257,
                  kKeyF11 = 300, kKeyBackspace = 259, kKeySpace = 32, kKeyLeftShift = 340, kKeyX = 88;

// The title's items, in order (v1.1), and the ONLINE page's.
enum TitleItem : int { kPlay, kOnline, kGarage, kSettings, kCredits, kQuit };
enum OnlineItem : int { kHost, kJoin, kLan };
constexpr int kStart = 4; // the PLAY page's Start: Arena, Opponents, Difficulty, Length, Start, Back

KeyCode key(const MenuFlow& f, Bindable a, size_t slot)
{
    return f.settings().bindings.keys[static_cast<size_t>(a)][slot];
}

// Moves the focus down to item `index` of the current page, wrapping.
void focusOn(MenuFlow& f, int index)
{
    while (f.menu().focus != index) {
        REQUIRE(f.update(MenuNav::Down).sound.has_value());
    }
}

// Moves the focus to item `index` and selects it.
MenuStep pick(MenuFlow& f, int index)
{
    focusOn(f, index);
    return f.update(MenuNav::Select);
}

MenuFlow at(MenuPage page, uint32_t xp = 0)
{
    MenuFlow f(Settings{}, Profile{.xp = xp});
    switch (page) {
    case MenuPage::Practice:
        pick(f, kPlay);
        break;
    case MenuPage::Online:
        pick(f, kOnline);
        break;
    case MenuPage::Garage:
        pick(f, kGarage);
        break;
    case MenuPage::Credits:
        pick(f, kCredits);
        break;
    case MenuPage::Settings:
        pick(f, kSettings);
        break;
    case MenuPage::Video:
    case MenuPage::Audio:
    case MenuPage::Controls:
        pick(f, kSettings);
        pick(f, static_cast<int>(page) - static_cast<int>(MenuPage::Video)); // Video, Audio, Controls lead the page
        break;
    default:
        break;
    }
    REQUIRE(f.page() == page);
    return f;
}

} // namespace

TEST_SUITE("game/menu-flow") {
TEST_CASE("title items are PLAY, ONLINE, GARAGE, SETTINGS, CREDITS, QUIT with PLAY focused")
{
    MenuFlow f(Settings{}, Profile{});
    REQUIRE(f.page() == MenuPage::Title);
    const kr::game::Menu& m = f.menu();
    REQUIRE(m.items.size() == 6);
    const char* labels[] = {"PLAY", "ONLINE", "GARAGE", "SETTINGS", "CREDITS", "QUIT"};
    for (size_t i = 0; i < m.items.size(); ++i) {
        CHECK(m.items[i].label == labels[i]);
    }
    CHECK(m.focus == kPlay);
    CHECK(m.items[kPlay].style == kr::game::ItemStyle::Primary);
    const MenuStep quit = pick(f, kQuit);
    CHECK(std::holds_alternative<kr::game::Quit>(quit.intent));
    CHECK(quit.sound == SfxId::UiSelect);
}

TEST_CASE("ONLINE opens Host, Join, LAN list, Back; Host is an intent and LAN list joins with no address")
{
    MenuFlow f = at(MenuPage::Online);
    const kr::game::Menu& m = f.menu();
    REQUIRE(m.items.size() == 4);
    CHECK(m.items[kHost].label == "Host");
    CHECK(m.items[kJoin].label == "Join");
    CHECK(m.items[kLan].label == "LAN list");
    CHECK(m.items[3].label == "Back");
    CHECK(std::holds_alternative<kr::game::OpenHost>(pick(f, kHost).intent));
    const MenuStep lan = pick(f, kLan);
    const auto* join = std::get_if<kr::game::OpenJoin>(&lan.intent);
    REQUIRE(join != nullptr);
    CHECK(join->address.empty());
}

TEST_CASE("Join edits an address; Enter joins it, and an empty one is refused")
{
    MenuFlow f = at(MenuPage::Online);
    pick(f, kJoin);
    REQUIRE(f.capturing());
    f.update(MenuNav::None, 0, "192.168.1.5");
    const MenuStep joined = f.update(MenuNav::Select, kKeyEnter);
    const auto* join = std::get_if<kr::game::OpenJoin>(&joined.intent);
    REQUIRE(join != nullptr);
    CHECK(join->address == "192.168.1.5");
    CHECK_FALSE(f.capturing());

    pick(f, kJoin);                         // the field keeps the address typed last
    f.update(MenuNav::None, 0, "\b\b\b\b"); // v1.2: Backspace comes as '\b' in the typed text
    REQUIRE(f.capturing());
    f.update(MenuNav::None, 0, std::string(16, '\b'));
    REQUIRE(f.capturing());
    const MenuStep empty = f.update(MenuNav::Select, kKeyEnter);
    CHECK(std::holds_alternative<std::monostate>(empty.intent));
    CHECK(empty.sound == SfxId::UiBack);
}

TEST_CASE("PLAY opens the arena-card page with arena, opponents, difficulty, length, Start, Back")
{
    MenuFlow f = at(MenuPage::Practice);
    const kr::game::Menu& m = f.menu();
    REQUIRE(m.items.size() == 6);
    const char* labels[] = {"Arena", "Opponents", "Difficulty", "Length", "START", "Back"};
    for (size_t i = 0; i < m.items.size(); ++i) {
        CHECK(m.items[i].label == labels[i]);
    }
    CHECK(m.items[0].style == kr::game::ItemStyle::Cards);
    CHECK(m.items[0].choices.size() == static_cast<size_t>(kr::sim::kArenaCount));
    CHECK(m.items[kStart].style == kr::game::ItemStyle::Primary);
    CHECK(m.focus == kStart);
}

TEST_CASE("Title, PLAY, then Start gives the setup chosen")
{
    MenuFlow f = at(MenuPage::Practice);
    focusOn(f, 0);                                          // Arena, past Back
    CHECK(f.update(MenuNav::Right).sound == SfxId::UiMove); // from Lava Isle (v1.1 P0-4) to Sky Docks
    f.update(MenuNav::Down);
    for (int i = 0; i < 4; ++i) {
        f.update(MenuNav::Left); // 7 opponents down to 3
    }
    f.update(MenuNav::Down);
    f.update(MenuNav::Right); // Hard
    f.update(MenuNav::Down);
    f.update(MenuNav::Right); // 5 minutes
    const MenuStep start = pick(f, kStart);
    const auto* practice = std::get_if<StartPractice>(&start.intent);
    REQUIRE(practice != nullptr);
    CHECK(static_cast<int>(practice->setup.arena) == 2);
    CHECK(practice->setup.karts == 4);
    CHECK(practice->setup.level == kr::sim::BotLevel::Hard);
    CHECK(practice->setup.matchSeconds == 300);
}

TEST_CASE("select on PLAY, then select again, starts a practice match with the setup's defaults: Start is focused")
{
    MenuFlow f(Settings{}, Profile{});
    CHECK(f.update(MenuNav::Select).sound == SfxId::UiSelect);
    REQUIRE(f.page() == MenuPage::Practice);
    const MenuStep start = f.update(MenuNav::Select); // no move between the two presses
    const auto* practice = std::get_if<StartPractice>(&start.intent);
    REQUIRE(practice != nullptr);
    const kr::game::PracticeSetup defaults;
    CHECK(practice->setup.arena == defaults.arena);
    CHECK(practice->setup.karts == defaults.karts);
    CHECK(practice->setup.level == defaults.level);
    CHECK(practice->setup.matchSeconds == defaults.matchSeconds);
}

TEST_CASE("the garage equips an unlocked paint at once and refuses a locked one")
{
    // Level 1: Graphite (level 2) is locked. It is previewed, never equipped, and Select is refused.
    MenuFlow locked = at(MenuPage::Garage);
    const MenuStep preview = locked.update(MenuNav::Right);
    CHECK(std::holds_alternative<std::monostate>(preview.intent));
    CHECK(locked.garageLook().paint == 1);
    CHECK(locked.look() == KartLook{});
    const MenuStep refused = locked.update(MenuNav::Select);
    CHECK(std::holds_alternative<std::monostate>(refused.intent));
    CHECK(refused.sound == SfxId::UiBack);
    CHECK(locked.update(MenuNav::Back).sound == SfxId::UiBack);
    CHECK(locked.page() == MenuPage::Title);
    CHECK(locked.garageLook() == KartLook{}); // the preview went back to what is equipped

    // Level 2 (100 XP): Graphite is equipped as soon as it is chosen.
    MenuFlow open = at(MenuPage::Garage, 100);
    const MenuStep chosen = open.update(MenuNav::Right);
    const auto* equip = std::get_if<EquipLook>(&chosen.intent);
    REQUIRE(equip != nullptr);
    CHECK(equip->look == KartLook{.paint = 1});
    CHECK(open.look() == KartLook{.paint = 1});
}

TEST_CASE("the garage starts from the profile's look, clamped to the level")
{
    MenuFlow f(Settings{}, Profile{.xp = 100, .look = {.paint = 1, .topper = 3, .wheels = 2}});
    CHECK(f.look() == KartLook{.paint = 1});
    CHECK(f.garageLook() == KartLook{.paint = 1});
}

TEST_CASE("rebinding: Select arms the capture and the next key binds")
{
    MenuFlow f = at(MenuPage::Controls);
    // Throttle, first key (W).
    CHECK(f.update(MenuNav::Select).sound == SfxId::UiSelect);
    CHECK(f.capturing());
    const MenuStep bound = f.update(MenuNav::None, kKeyI);
    CHECK_FALSE(f.capturing());
    const auto* apply = std::get_if<ApplySettings>(&bound.intent);
    REQUIRE(apply != nullptr);
    CHECK(apply->settings.bindings.keys[static_cast<size_t>(Bindable::Throttle)][0] == kKeyI);
    CHECK(key(f, Bindable::Throttle, 0) == kKeyI);
    CHECK(key(f, Bindable::Throttle, 1) == defaultBindings().keys[0][1]); // Up stays
}

TEST_CASE("rebinding swaps a key that another action holds")
{
    MenuFlow f = at(MenuPage::Controls);
    f.update(MenuNav::Select);      // Throttle's W
    f.update(MenuNav::None, kKeyS); // Brake's S
    CHECK(key(f, Bindable::Throttle, 0) == kKeyS);
    CHECK(key(f, Bindable::Brake, 0) == kKeyW);
}

TEST_CASE("rebinding refuses F11, Q and Enter, and Back cancels")
{
    MenuFlow f = at(MenuPage::Controls);
    const Settings before = f.settings();
    f.update(MenuNav::Select);
    for (const KeyCode k : {kKeyF11, kKeyQ, kKeyEnter}) {
        CAPTURE(k);
        const MenuStep refused = f.update(MenuNav::None, k);
        CHECK(std::holds_alternative<std::monostate>(refused.intent));
        CHECK(refused.sound == SfxId::UiBack);
        CHECK(f.capturing()); // still waiting for a key
    }
    f.update(MenuNav::Back);
    CHECK_FALSE(f.capturing());
    CHECK(f.page() == MenuPage::Controls);
    CHECK(f.settings().bindings.keys == before.bindings.keys);
}

TEST_CASE("Escape binds only in Pause's slots: elsewhere it cancels, and it is never swapped out of Pause")
{
    MenuFlow f = at(MenuPage::Controls);
    f.update(MenuNav::Select);
    f.update(MenuNav::Back, kKeyEscape); // Escape in Throttle's slot: cancel
    CHECK_FALSE(f.capturing());
    CHECK(key(f, Bindable::Throttle, 0) == kKeyW);

    // Pause's second key (P) takes Escape, which moves P to its first.
    for (int i = 0; i < static_cast<int>(Bindable::Pause); ++i) {
        f.update(MenuNav::Down);
    }
    f.update(MenuNav::Right);
    f.update(MenuNav::Select);
    f.update(MenuNav::Back, kKeyEscape);
    CHECK(key(f, Bindable::Pause, 0) == kKeyP);
    CHECK(key(f, Bindable::Pause, 1) == kKeyEscape);

    // Binding W there would put Escape on Throttle, which may not hold it: Throttle's slot is left unbound instead.
    f.update(MenuNav::Select);
    f.update(MenuNav::None, kKeyW);
    CHECK(key(f, Bindable::Pause, 1) == kKeyW);
    CHECK(key(f, Bindable::Throttle, 0) == 0);
}

TEST_CASE("the name: typed characters of the font's set, Backspace, then Select keeps it")
{
    MenuFlow f = at(MenuPage::Settings);
    pick(f, 3); // Name
    REQUIRE(f.capturing());
    for (int i = 0; i < 32; ++i) {
        f.update(MenuNav::None, kKeyBackspace, "\b"); // start from an empty name (the default is "Player")
    }
    f.update(MenuNav::None, 0, "Ac|e");
    f.update(MenuNav::None, kKeyBackspace, "\b");
    f.update(MenuNav::None, 0, "x");
    for (int i = 0; i < 20; ++i) {
        f.update(MenuNav::None, 0, "z"); // capped at 16
    }
    const MenuStep kept = f.update(MenuNav::Select);
    CHECK_FALSE(f.capturing());
    const auto* apply = std::get_if<ApplySettings>(&kept.intent);
    REQUIRE(apply != nullptr);
    CHECK(apply->settings.name == kr::game::sanitizeName("Acxzzzzzzzzzzzzz"));

    pick(f, 3);
    f.update(MenuNav::None, 0, "Bob");
    f.update(MenuNav::Back);
    CHECK_FALSE(f.capturing());
    CHECK(f.page() == MenuPage::Settings);
    CHECK(f.settings().name == apply->settings.name);
}

TEST_CASE("v1.2: in the name field Space types and Backspace ('\\b') deletes, whatever else shares their frame; Select "
          "keeps what that frame typed, and Back cancels (review I2)")
{
    MenuFlow f = at(MenuPage::Settings);
    pick(f, 3); // Name
    REQUIRE(f.capturing());
    // As the app sends them while a field types: Select and Back only for the field's own keys (Enter, Esc...);
    // Space as ' ' and Backspace as '\b' in the typed text, a held Backspace's repeats as more of them.
    f.update(MenuNav::None, 0, std::string(32, '\b'));
    REQUIRE(f.capturing());
    f.update(MenuNav::None, 0, "Ann");
    f.update(MenuNav::None, kKeyLeftShift, " "); // Shift + Space: Shift first in the frame's keys, Space types
    f.update(MenuNav::None, 0, "Lex");
    f.update(MenuNav::None, kKeyX, "\by"); // a letter and Backspace in one frame: the delete, then the letter
    REQUIRE(f.capturing());
    CHECK(f.menu().items[3].choices.front() == "Ann Ley_");
    const MenuStep kept = f.update(MenuNav::Select, kKeyS, "s"); // a letter and Enter in one frame: typed, then kept
    CHECK_FALSE(f.capturing());
    const auto* apply = std::get_if<ApplySettings>(&kept.intent);
    REQUIRE(apply != nullptr);
    CHECK(apply->settings.name == "Ann Leys");

    pick(f, 3);
    f.update(MenuNav::None, 0, "\b");
    const MenuStep spaceEnter = f.update(MenuNav::Select, kKeySpace, " "); // Space, then Enter, in one frame
    CHECK_FALSE(f.capturing());
    REQUIRE(std::get_if<ApplySettings>(&spaceEnter.intent) != nullptr);
    CHECK(f.settings().name == "Ann Ley");

    pick(f, 3);
    f.update(MenuNav::None, 0, "x");
    f.update(MenuNav::Back, kKeyEscape); // Escape cancels
    CHECK_FALSE(f.capturing());
    CHECK(f.settings().name == "Ann Ley");
}

TEST_CASE("v1.2: a button already down when the flow starts (held from a match back to the title) is no click until "
          "it is released and pressed again")
{
    MenuFlow f(Settings{}, Profile{});
    const kr::game::MenuLayout layout = kr::game::layoutMenu(f.menu(), 1920, 1080, 1.0f);
    const kr::game::UiRect online = layout.items[kOnline];
    const float x = online.x + online.w / 2.0f, y = online.y + online.h / 2.0f;
    CHECK_FALSE(f.pointer(layout, {x, y, false, true}).sound.has_value());  // held from before the flow
    CHECK_FALSE(f.pointer(layout, {x, y, false, false}).sound.has_value()); // released: no click
    CHECK(f.page() == MenuPage::Title);
    f.pointer(layout, {x, y, false, true});
    CHECK(f.pointer(layout, {x, y, false, false}).sound == SfxId::UiSelect);
    CHECK(f.page() == MenuPage::Online);
}

TEST_CASE("a click through the flow selects the item under the mouse on release, and is ignored while a field captures")
{
    MenuFlow f(Settings{}, Profile{});
    const kr::game::MenuLayout layout = kr::game::layoutMenu(f.menu(), 1920, 1080, 1.0f);
    const kr::game::UiRect online = layout.items[kOnline];
    const float x = online.x + online.w / 2.0f, y = online.y + online.h / 2.0f;
    CHECK(f.pointer(layout, {x, y, true, false}).sound == SfxId::UiMove); // hovered: the focus moves
    CHECK(f.menu().focus == kOnline);
    CHECK(std::holds_alternative<std::monostate>(f.pointer(layout, {x, y, false, true}).intent));
    CHECK(f.page() == MenuPage::Title); // pressed, not yet released
    CHECK(f.pointer(layout, {x, y, false, false}).sound == SfxId::UiSelect);
    CHECK(f.page() == MenuPage::Online);

    MenuFlow typing = at(MenuPage::Settings);
    pick(typing, 3);
    const kr::game::MenuLayout settings = kr::game::layoutMenu(typing.menu(), 1920, 1080, 1.0f);
    const kr::game::UiRect back = settings.items[4];
    typing.pointer(settings, {back.x + 4.0f, back.y + 4.0f, true, true});
    typing.pointer(settings, {back.x + 4.0f, back.y + 4.0f, false, false});
    CHECK(typing.capturing());
    CHECK(typing.page() == MenuPage::Settings);
}

TEST_CASE("video and audio changes apply at once")
{
    MenuFlow video = at(MenuPage::Video);
    const MenuStep on = video.update(MenuNav::Right);
    const auto* full = std::get_if<ApplySettings>(&on.intent);
    REQUIRE(full != nullptr);
    CHECK(full->settings.fullscreen);
    video.update(MenuNav::Down);
    const MenuStep lower = video.update(MenuNav::Left);
    const auto* scale = std::get_if<ApplySettings>(&lower.intent);
    REQUIRE(scale != nullptr);
    CHECK(scale->settings.renderScale == doctest::Approx(0.95f));

    focusOn(video, 3);
    const MenuStep still = video.update(MenuNav::Right);
    const auto* motion = std::get_if<ApplySettings>(&still.intent);
    REQUIRE(motion != nullptr);
    CHECK(motion->settings.reducedMotion);

    MenuFlow audio = at(MenuPage::Audio);
    const MenuStep quieter = audio.update(MenuNav::Left);
    const auto* master = std::get_if<ApplySettings>(&quieter.intent);
    REQUIRE(master != nullptr);
    CHECK(master->settings.volumeMaster == 70);
}

TEST_CASE("Back from every page reaches the title")
{
    for (const MenuPage page :
         {MenuPage::Title, MenuPage::Practice, MenuPage::Online, MenuPage::Settings, MenuPage::Video, MenuPage::Audio,
          MenuPage::Controls, MenuPage::Garage, MenuPage::Credits}) {
        CAPTURE(static_cast<int>(page));
        MenuFlow f = at(page);
        for (int i = 0; i < 2 && f.page() != MenuPage::Title; ++i) {
            f.update(MenuNav::Back);
        }
        CHECK(f.page() == MenuPage::Title);
    }
}

TEST_CASE("the credits name the licences, and their only item to select is Back")
{
    MenuFlow f = at(MenuPage::Credits);
    const kr::game::Menu& m = f.menu();
    REQUIRE(!m.items.empty());
    CHECK(m.items[static_cast<size_t>(m.focus)].label == "Back");
    bool ofl = false; // the font's licence, on the right of its line
    for (const kr::game::MenuItem& item : m.items) {
        ofl = ofl || (!item.choices.empty() && item.choices[0].find("OFL") != std::string::npos);
    }
    CHECK(ofl);
    pick(f, m.focus);
    CHECK(f.page() == MenuPage::Title);
}
} // TEST_SUITE("game/menu-flow")
