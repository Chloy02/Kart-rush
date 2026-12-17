// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/ui/MenuFlow.hpp"

#include "game/save/KeyValueText.hpp" // kv::trim
#include "game/save/Progression.hpp"
#include "game/ui/KeyNames.hpp"
#include "sim/world/Arenas.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <raylib.h> // KEY_ESCAPE, KEY_BACKSPACE, KEY_SPACE
#include <utility>
#include <vector>

namespace kr::game {

namespace {

// Each page's items, in order; every page but the title ends with Back.
enum TitleItem : int { kPlay, kOnline, kGarage, kSettings, kCredits, kQuit };
enum PracticeItem : int { kArena, kOpponents, kDifficulty, kLength, kStart };
enum OnlineItem : int { kHost, kJoin, kLan };
enum SettingsItem : int { kVideo, kAudio, kControls, kName };
enum VideoItem : int { kFullscreen, kRenderScale, kVsync, kReducedMotion };
enum AudioItem : int { kMaster, kEffects, kMusic };

constexpr std::array<int, 3> kLengths{120, 180, 300}; // seconds: 2, 3 or 5 minutes (D24)
constexpr std::array<const char*, static_cast<size_t>(Bindable::Count)> kActions{"Throttle",    "Brake", "Steer left",
                                                                                 "Steer right", "Fire",  "Pause"};
constexpr size_t kNameMax = 16;    // D25
constexpr size_t kAddressMax = 64; // a host name or an IP address
constexpr const char* kNoAddress = "type an address";

MenuItem plain(std::string label, bool enabled = true)
{
    return {std::move(label), {}, 0, enabled};
}

MenuItem primary(std::string label)
{
    return {std::move(label), {}, 0, true, ItemStyle::Primary};
}

MenuItem choice(std::string label, std::vector<std::string> choices, int at)
{
    return {std::move(label), std::move(choices), at, true};
}

// "0%" to "100%" in `step`s, from `from`.
std::vector<std::string> percents(int from, int step)
{
    std::vector<std::string> out;
    for (int v = from; v <= 100; v += step) {
        out.push_back(std::to_string(v) + "%");
    }
    return out;
}

int nearest(float value, float from, float step, int count)
{
    return std::clamp(static_cast<int>(std::lround((value - from) / step)), 0, count - 1);
}

// A key this action may hold: one with a name that reservedKey allows, or Escape in Pause's slots.
bool mayBind(Bindable action, KeyCode k)
{
    return !keyName(k).empty() && (!reservedKey(k) || (action == Bindable::Pause && k == KEY_ESCAPE));
}

std::string keyLabel(KeyCode k)
{
    const std::string_view name = keyName(k);
    return name.empty() ? "-" : std::string(name);
}

// sim::ArenaId's titles, in id order (D3).
std::vector<std::string> arenaTitles()
{
    std::vector<std::string> titles;
    for (int id = 0; id < sim::kArenaCount; ++id) {
        titles.emplace_back(sim::arenaTitle(static_cast<sim::ArenaId>(id)));
    }
    return titles;
}

int last(const Menu& m)
{
    return static_cast<int>(m.items.size()) - 1;
}

} // namespace

MenuFlow::MenuFlow(Settings settings, const Profile& profile)
    : settings_(std::move(settings)), level_(levelForXp(profile.xp))
{
    look_ = clampLook(profile.look, level_);

    at(MenuPage::Title) = {
        "KART RUSH",
        {primary("PLAY"), plain("ONLINE"), plain("GARAGE"), plain("SETTINGS"), plain("CREDITS"), plain("QUIT")},
        kPlay,
        true};

    // PLAY: the arenas as cards, the rest of the setup under them; Start has the focus, so Select twice from the title
    // starts a match with the defaults.
    const PracticeSetup d;
    const auto length = std::ranges::find(kLengths, d.matchSeconds) - kLengths.begin();
    MenuItem arenas = choice("Arena", arenaTitles(), static_cast<int>(d.arena));
    arenas.style = ItemStyle::Cards;
    at(MenuPage::Practice) = {"PLAY",
                              {arenas, choice("Opponents", {"0", "1", "2", "3", "4", "5", "6", "7"}, d.karts - 1),
                               choice("Difficulty", {"Easy", "Normal", "Hard"}, static_cast<int>(d.level)),
                               choice("Length", {"2 min", "3 min", "5 min"}, static_cast<int>(length)),
                               primary("START"), plain("Back")},
                              kStart};

    at(MenuPage::Online) = {"ONLINE",
                            {plain("Host"), choice("Join", {kNoAddress}, 0), plain("LAN list"), plain("Back")}};

    at(MenuPage::Settings) = {
        "SETTINGS", {plain("Video"), plain("Audio"), plain("Controls"), choice("Name", {""}, 0), plain("Back")}};
    at(MenuPage::Video) = {"VIDEO",
                           {choice("Fullscreen", {"Off", "On"}, settings_.fullscreen ? 1 : 0),
                            choice("Render scale", percents(50, 5), nearest(settings_.renderScale, 0.5f, 0.05f, 11)),
                            choice("Vsync", {"Off", "On"}, settings_.vsync ? 1 : 0),
                            choice("Reduced motion", {"Off", "On"}, settings_.reducedMotion ? 1 : 0), plain("Back")}};
    const auto volume = [](int v) { return nearest(static_cast<float>(v), 0.0f, 10.0f, 11); };
    at(MenuPage::Audio) = {"AUDIO",
                           {choice("Master", percents(0, 10), volume(settings_.volumeMaster)),
                            choice("Effects", percents(0, 10), volume(settings_.volumeEffects)),
                            choice("Music", percents(0, 10), volume(settings_.volumeMusic)), plain("Back")}};
    Menu& controls = at(MenuPage::Controls);
    controls.title = "CONTROLS";
    for (const char* action : kActions) {
        controls.items.push_back(choice(action, {"", ""}, 0));
    }
    controls.items.push_back(plain("Back"));

    // The garage: every item by name, a locked one with its level. The look shown starts as the equipped one.
    Menu& garage = at(MenuPage::Garage);
    garage.title = "GARAGE · LEVEL " + std::to_string(level_);
    const std::array<const char*, 3> slots{"Paint", "Topper", "Wheels"};
    for (size_t slot = 0; slot < slots.size(); ++slot) {
        MenuItem item = choice(slots[slot], {}, 0);
        for (const Cosmetic& c : cosmetics()) {
            if (static_cast<size_t>(c.slot) == slot) {
                std::string name(c.name);
                item.choices.push_back(
                    c.unlockLevel <= level_ ? name : name + " (level " + std::to_string(c.unlockLevel) + ")");
            }
        }
        garage.items.push_back(std::move(item));
    }
    garage.items.push_back(plain("Back"));
    showLook(look_);

    // The licences (ADR-007; third_party/README.md): the name on the left, the licence on the right.
    const auto credit = [](std::string who, std::string licence) {
        return MenuItem{std::move(who), {std::move(licence)}, 0, false};
    };
    at(MenuPage::Credits) = {
        "CREDITS",
        {credit("Kart Rush · Kart Rush contributors", "GPL-3.0-or-later"),
         credit("Lilita One font · Juan Montoreano", "SIL OFL 1.1"), credit("raylib · Ramon Santamaria", "zlib"),
         credit("GLFW, stb, miniaudio... (in raylib)", "permissive"), credit("Jolt Physics · Jorrit Rouwe", "MIT"),
         credit("ENet · Lee Salzman", "MIT"), credit("Recast & Detour · Mikko Mononen", "zlib"),
         plain("Sounds, music, arenas and karts: made in code", false), plain("Back")}};
    at(MenuPage::Credits).focus = last(at(MenuPage::Credits));
    refresh();
}

KartLook MenuFlow::garageLook() const
{
    const Menu& g = pages_[static_cast<size_t>(MenuPage::Garage)];
    const auto index = [&g](size_t slot) { return static_cast<uint8_t>(g.items[slot].choice); };
    return {index(0), index(1), index(2), 0};
}

void MenuFlow::showLook(KartLook look)
{
    Menu& g = at(MenuPage::Garage);
    g.items[0].choice = look.paint;
    g.items[1].choice = look.topper;
    g.items[2].choice = look.wheels;
}

MenuStep MenuFlow::update(MenuNav nav, KeyCode pressed, std::string_view typed)
{
    if (captureAction_ >= 0) {
        return captureKey(pressed, nav);
    }
    if (edit_) {
        return editText(pressed, nav, typed);
    }
    return step(navigate(at(page_), nav));
}

MenuStep MenuFlow::pointer(const MenuLayout& layout, const Pointer& p)
{
    if (capturing()) { // the field or the binding has the input; a press made now acts on nothing when released
        pointer_ = {.item = -1, .part = -1, .wasDown = p.down};
        return {};
    }
    return step(point(at(page_), layout, p, pointer_));
}

MenuStep MenuFlow::step(MenuOutcome outcome)
{
    switch (outcome) {
    case MenuOutcome::Moved:
        return {{}, SfxId::UiMove};
    case MenuOutcome::Changed:
        return changed();
    case MenuOutcome::Selected:
        return select();
    case MenuOutcome::Back:
        return back();
    case MenuOutcome::None:
        break;
    }
    return {};
}

MenuStep MenuFlow::changed()
{
    const Menu& m = menu();
    const auto pick = [&m](int item) { return m.items[static_cast<size_t>(item)].choice; };
    switch (page_) {
    case MenuPage::Video:
        settings_.fullscreen = pick(kFullscreen) == 1;
        settings_.renderScale = 0.5f + 0.05f * static_cast<float>(pick(kRenderScale));
        settings_.vsync = pick(kVsync) == 1;
        settings_.reducedMotion = pick(kReducedMotion) == 1;
        return {ApplySettings{settings_}, SfxId::UiMove};
    case MenuPage::Audio:
        settings_.volumeMaster = 10 * pick(kMaster);
        settings_.volumeEffects = 10 * pick(kEffects);
        settings_.volumeMusic = 10 * pick(kMusic);
        return {ApplySettings{settings_}, SfxId::UiMove};
    case MenuPage::Garage: {
        // The focused slot changed: equip its item if the level has unlocked it, else it is only shown.
        KartLook next = look_;
        const std::array<uint8_t*, 3> slots{&next.paint, &next.topper, &next.wheels};
        *slots[static_cast<size_t>(m.focus)] = static_cast<uint8_t>(pick(m.focus));
        if (clampLook(next, level_) == next) {
            look_ = next;
            return {EquipLook{look_}, SfxId::UiMove};
        }
        return {{}, SfxId::UiMove};
    }
    default: // Practice's choices are read at Start; Controls' pick a slot
        refresh();
        return {{}, SfxId::UiMove};
    }
}

MenuStep MenuFlow::select()
{
    const int focus = menu().focus;
    if (page_ != MenuPage::Title && focus == last(menu())) {
        return back();
    }
    switch (page_) {
    case MenuPage::Title:
        switch (focus) {
        case kPlay:
            go(MenuPage::Practice);
            break;
        case kOnline:
            go(MenuPage::Online);
            break;
        case kGarage:
            go(MenuPage::Garage);
            break;
        case kSettings:
            go(MenuPage::Settings);
            break;
        case kCredits:
            go(MenuPage::Credits);
            break;
        default:
            return {Quit{}, SfxId::UiSelect};
        }
        return {{}, SfxId::UiSelect};
    case MenuPage::Practice: {
        if (focus != kStart) {
            return {};
        }
        const Menu& m = menu();
        PracticeSetup setup;
        setup.arena = static_cast<sim::ArenaId>(m.items[kArena].choice);
        setup.karts = 1 + m.items[kOpponents].choice;
        setup.level = static_cast<sim::BotLevel>(m.items[kDifficulty].choice);
        setup.matchSeconds = kLengths[static_cast<size_t>(m.items[kLength].choice)];
        return {StartPractice{setup}, SfxId::UiSelect};
    }
    case MenuPage::Online:
        if (focus == kHost) {
            return {OpenHost{}, SfxId::UiSelect};
        }
        if (focus == kLan) {
            return {OpenJoin{}, SfxId::UiSelect};
        }
        edit_ = address_;
        refresh();
        return {{}, SfxId::UiSelect};
    case MenuPage::Settings:
        if (focus == kName) {
            edit_ = settings_.name;
            refresh();
        } else {
            go(focus == kVideo ? MenuPage::Video : focus == kAudio ? MenuPage::Audio : MenuPage::Controls);
        }
        return {{}, SfxId::UiSelect};
    case MenuPage::Controls:
        captureAction_ = focus;
        refresh();
        return {{}, SfxId::UiSelect};
    case MenuPage::Garage: {
        // An unlocked item was equipped when it was chosen, so an item shown but not worn is locked: refused.
        const std::array<uint8_t, 3> worn{look_.paint, look_.topper, look_.wheels};
        const bool isWorn = menu().items[static_cast<size_t>(focus)].choice == worn[static_cast<size_t>(focus)];
        return {{}, isWorn ? SfxId::UiSelect : SfxId::UiBack};
    }
    default:
        return {};
    }
}

MenuStep MenuFlow::back()
{
    switch (page_) {
    case MenuPage::Title:
        return {};
    case MenuPage::Video:
    case MenuPage::Audio:
    case MenuPage::Controls:
        go(MenuPage::Settings);
        break;
    case MenuPage::Garage:
        showLook(look_);
        go(MenuPage::Title);
        break;
    default:
        go(MenuPage::Title);
        break;
    }
    return {{}, SfxId::UiBack};
}

MenuStep MenuFlow::captureKey(KeyCode pressed, MenuNav nav)
{
    const auto action = static_cast<Bindable>(captureAction_);
    const bool cancel = pressed == 0 ? nav == MenuNav::Back : pressed == KEY_ESCAPE && action != Bindable::Pause;
    if (cancel) {
        captureAction_ = -1;
        refresh();
        return {{}, SfxId::UiBack};
    }
    if (pressed == 0) {
        return {};
    }
    if (!mayBind(action, pressed)) {
        return {{}, SfxId::UiBack}; // refused; the capture waits on
    }
    auto& keys = settings_.bindings.keys;
    const size_t slot = static_cast<size_t>(menu().items[static_cast<size_t>(captureAction_)].choice);
    const KeyCode old = keys[static_cast<size_t>(captureAction_)][slot];
    // The slot that held the key takes this slot's old one, if it may hold it.
    for (size_t a = 0; a < keys.size(); ++a) {
        for (KeyCode& k : keys[a]) {
            if (k == pressed) {
                k = mayBind(static_cast<Bindable>(a), old) ? old : 0;
            }
        }
    }
    keys[static_cast<size_t>(captureAction_)][slot] = pressed;
    captureAction_ = -1;
    refresh();
    return {ApplySettings{settings_}, SfxId::UiSelect};
}

MenuStep MenuFlow::editText(KeyCode pressed, MenuNav nav, std::string_view typed)
{
    // Space and Backspace are Select and Back in the menus; in a field they type and delete.
    const bool name = page_ == MenuPage::Settings;
    if (nav == MenuNav::Select && pressed != KEY_SPACE) {
        const std::string text = *edit_;
        edit_.reset();
        if (name) {
            settings_.name = sanitizeName(text);
            refresh();
            return {ApplySettings{settings_}, SfxId::UiSelect};
        }
        address_ = std::string(kv::trim(text));
        refresh();
        if (address_.empty()) {
            return {{}, SfxId::UiBack};
        }
        return {OpenJoin{address_}, SfxId::UiSelect};
    }
    if (nav == MenuNav::Back && pressed != KEY_BACKSPACE) {
        edit_.reset();
        refresh();
        return {{}, SfxId::UiBack};
    }
    std::string& text = *edit_;
    const std::string before = text;
    if (pressed == KEY_BACKSPACE && !text.empty()) {
        text.pop_back();
    }
    const size_t most = name ? kNameMax : kAddressMax;
    for (const char c : typed) {
        // The HUD font's set (D25): printable ASCII but '|'. Bytes of other UTF-8 characters are >= 0x80.
        if (c >= 0x20 && c <= 0x7E && c != '|' && (name || c != ' ') && text.size() < most) {
            text.push_back(c);
        }
    }
    if (text == before) {
        return {};
    }
    refresh();
    return {{}, SfxId::UiMove};
}

void MenuFlow::go(MenuPage p)
{
    page_ = p;
    pointer_.item = -1; // a press made on the page before acts on nothing here
    refresh();
}

void MenuFlow::refresh()
{
    // Each action's two keys, the slot that Left and Right pick in brackets (or waiting for a key).
    Menu& controls = at(MenuPage::Controls);
    for (size_t a = 0; a < kActions.size(); ++a) {
        MenuItem& item = controls.items[a];
        for (size_t picked = 0; picked < 2; ++picked) {
            std::string text;
            for (size_t slot = 0; slot < 2; ++slot) {
                std::string key = keyLabel(settings_.bindings.keys[a][slot]);
                if (slot == picked) {
                    const bool waiting = captureAction_ == static_cast<int>(a) && item.choice == static_cast<int>(slot);
                    key = "[" + (waiting ? std::string("press a key") : key) + "]";
                }
                text += (slot == 0 ? "" : " / ") + key;
            }
            item.choices[picked] = text;
        }
    }
    const bool editing = edit_.has_value();
    at(MenuPage::Settings).items[kName].choices = {editing && page_ == MenuPage::Settings ? *edit_ + "_"
                                                                                          : settings_.name};
    const std::string address = editing && page_ == MenuPage::Online ? *edit_ + "_" : address_;
    at(MenuPage::Online).items[kJoin].choices = {address.empty() ? kNoAddress : address};
}

} // namespace kr::game
