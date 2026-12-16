// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The menus' flow (M6 D24): the title's entries, the practice setup it returns, the garage's locks (D23), rebinding
// (D20) and the name (D25), and Back from every page to the title.
#include "game/ui/MenuFlow.hpp"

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
                  kKeyF11 = 300, kKeyBackspace = 259;

// The title's items, in order (D24).
enum TitleItem : int { kPractice, kHost, kJoin, kGarage, kSettings, kCredits, kQuit };

KeyCode key(const MenuFlow& f, Bindable a, size_t slot)
{
    return f.settings().bindings.keys[static_cast<size_t>(a)][slot];
}

// Moves the focus down to item `index` of the current page (the pages start at their first item) and selects it.
MenuStep pick(MenuFlow& f, int index)
{
    while (f.menu().focus != index) {
        REQUIRE(f.update(MenuNav::Down).sound.has_value());
    }
    return f.update(MenuNav::Select);
}

MenuFlow at(MenuPage page, uint32_t xp = 0)
{
    MenuFlow f(Settings{}, Profile{.xp = xp});
    switch (page) {
    case MenuPage::Practice:
        pick(f, kPractice);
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
TEST_CASE("the title lists D24's entries; Host, Join and Quit are intents")
{
    MenuFlow f(Settings{}, Profile{});
    REQUIRE(f.page() == MenuPage::Title);
    REQUIRE(f.menu().items.size() == 7);
    CHECK(f.menu().items[kPractice].label == "Practice");
    CHECK(f.menu().items[kQuit].label == "Quit");
    CHECK(std::holds_alternative<kr::game::OpenHost>(pick(f, kHost).intent));
    CHECK(std::holds_alternative<kr::game::OpenJoin>(pick(f, kJoin).intent));
    const MenuStep quit = pick(f, kQuit);
    CHECK(std::holds_alternative<kr::game::Quit>(quit.intent));
    CHECK(quit.sound == SfxId::UiSelect);
}

TEST_CASE("Title, Practice, then Start gives the setup chosen")
{
    MenuFlow f = at(MenuPage::Practice);
    // Arena, Opponents, Difficulty, Length, Start, Back.
    CHECK(f.update(MenuNav::Right).sound == SfxId::UiMove); // Lava Isle
    f.update(MenuNav::Down);
    for (int i = 0; i < 4; ++i) {
        f.update(MenuNav::Left); // 7 opponents down to 3
    }
    f.update(MenuNav::Down);
    f.update(MenuNav::Right); // Hard
    f.update(MenuNav::Down);
    f.update(MenuNav::Right); // 5 minutes
    const MenuStep start = pick(f, 4);
    const auto* practice = std::get_if<StartPractice>(&start.intent);
    REQUIRE(practice != nullptr);
    CHECK(static_cast<int>(practice->setup.arena) == 1);
    CHECK(practice->setup.karts == 4);
    CHECK(practice->setup.level == kr::sim::BotLevel::Hard);
    CHECK(practice->setup.matchSeconds == 300);
}

TEST_CASE("Start straight away gives PracticeSetup's defaults")
{
    MenuFlow f = at(MenuPage::Practice);
    const MenuStep start = pick(f, 4);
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
        f.update(MenuNav::None, kKeyBackspace); // start from an empty name (the default is "Player")
    }
    f.update(MenuNav::None, 0, "Ac|e");
    f.update(MenuNav::None, kKeyBackspace);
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

    MenuFlow audio = at(MenuPage::Audio);
    const MenuStep quieter = audio.update(MenuNav::Left);
    const auto* master = std::get_if<ApplySettings>(&quieter.intent);
    REQUIRE(master != nullptr);
    CHECK(master->settings.volumeMaster == 70);
}

TEST_CASE("Back from every page reaches the title")
{
    for (const MenuPage page : {MenuPage::Title, MenuPage::Practice, MenuPage::Settings, MenuPage::Video,
                                MenuPage::Audio, MenuPage::Controls, MenuPage::Garage, MenuPage::Credits}) {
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
