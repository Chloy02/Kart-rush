// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The menus' pages (M6 D24, v1.1) as plain state: the title (PLAY, ONLINE, GARAGE, SETTINGS, CREDITS, QUIT), PLAY's
// arena cards and setup, ONLINE (host, join an address, the LAN's list), settings (video with reduced motion, audio,
// controls with rebinding, the name), the garage (D23) and the credits. Each frame the app feeds it one MenuNav, plus
// the key code pressed and the text typed while it captures, and the mouse (pointer); it answers with an intent for the
// app to act on and the UI sound to play. No raylib (rule P6): drawMenu draws the current page.
#pragma once

#include "game/app/PracticeSetup.hpp"
#include "game/audio/Synth.hpp"
#include "game/save/Cosmetics.hpp"
#include "game/save/Profile.hpp"
#include "game/save/Settings.hpp"
#include "game/ui/Menu.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace kr::game {

// Video, Audio and Controls are under Settings; the rest under Title. Practice is PLAY's page.
enum class MenuPage : uint8_t { Title, Practice, Online, Settings, Video, Audio, Controls, Garage, Credits, Count };

// What the flow asks of the app.
struct StartPractice {
    PracticeSetup setup;
};
struct OpenHost {};
struct OpenJoin {
    std::string address; // without a port (App's options give it); empty: the LAN's list
};
struct ApplySettings { // after every change on the video, audio and controls pages, and the name's
    Settings settings;
};
struct EquipLook { // the garage equipped an unlocked item
    KartLook look;
};
struct Quit {};
using MenuIntent = std::variant<std::monostate, StartPractice, OpenHost, OpenJoin, ApplySettings, EquipLook, Quit>;

struct MenuStep {
    MenuIntent intent;
    std::optional<SfxId> sound; // UiMove, UiSelect, or UiBack (which is also a refusal)
};

class MenuFlow {
  public:
    // Starts at the title. The garage unlocks by levelForXp(profile.xp) and shows clampLook(profile.look).
    MenuFlow(Settings settings, const Profile& profile);

    // One frame. `pressed` (Input::keyPressed) and `typed` (Input::typed) are read only while capturing().
    //  - Controls page: Left and Right pick an action's first or second key; Select arms the capture. The next key with
    //    a name (keyName) that reservedKey allows binds, and Escape binds in Pause's slots too; a key that another slot
    //    holds is swapped into this slot's place, or unbound if that slot may not take it (Escape outside Pause).
    //    Back, or Escape outside Pause, cancels; any other key is refused and the capture waits on.
    //  - The text fields, the name and ONLINE's join address: Select starts the edit; typed characters of the HUD
    //    font's set append (up to 16 for the name; the address takes no spaces) and a '\b' deletes, in order; then
    //    Select keeps it (the name sanitizeName's, ApplySettings; the address joins, OpenJoin, or with nothing typed is
    //    refused) and Back cancels. v1.2 (review I2): while typing(), send Select and Back from the field's own keys
    //    (Action::FieldSelect, FieldBack), so that Space and Backspace come only as typing (Input::typed).
    //  - Garage: Left and Right preview an item; an unlocked one is equipped at once (EquipLook). A locked one shows
    //  its
    //    level, and Select on it is refused. Leaving the garage puts the preview back to the equipped look.
    //  - Back goes up a page, from every page to the title.
    MenuStep update(MenuNav nav, KeyCode pressed = 0, std::string_view typed = {});
    // v1.1: one frame of the mouse over the current page laid out as `layout` (point's rules); nothing while capturing.
    MenuStep pointer(const MenuLayout& layout, const Pointer& p);

    [[nodiscard]] MenuPage page() const { return page_; }
    [[nodiscard]] const Menu& menu() const { return pages_[static_cast<size_t>(page_)]; }
    [[nodiscard]] const Menu& menu(MenuPage p) const { return pages_[static_cast<size_t>(p)]; } // any page, as it is
    // A key binding or the name is being captured: send `pressed` and `typed`, and do not map letters to MenuNav.
    [[nodiscard]] bool capturing() const { return captureAction_ >= 0 || edit_.has_value(); }
    [[nodiscard]] bool typing() const { return edit_.has_value(); } // a text field, not a key binding
    [[nodiscard]] const Settings& settings() const { return settings_; }
    [[nodiscard]] KartLook look() const { return look_; } // equipped
    [[nodiscard]] KartLook garageLook() const;            // the turntable's: the garage's current choices
    [[nodiscard]] int level() const { return level_; }

  private:
    MenuStep step(MenuOutcome outcome);
    MenuStep select();
    MenuStep back();
    MenuStep changed();
    MenuStep captureKey(KeyCode pressed, MenuNav nav);
    MenuStep editText(MenuNav nav, std::string_view typed);
    void go(MenuPage p);
    void showLook(KartLook look); // the garage's choices
    void refresh();               // the labels that show state: the keys, the name, the garage's level and locks
    [[nodiscard]] Menu& at(MenuPage p) { return pages_[static_cast<size_t>(p)]; }

    std::array<Menu, static_cast<size_t>(MenuPage::Count)> pages_;
    MenuPage page_ = MenuPage::Title;
    Settings settings_;
    KartLook look_;
    int level_ = 1;
    int captureAction_ = -1;          // a Bindable, while capturing; its slot is the item's choice
    std::optional<std::string> edit_; // a text field's text while it is edited: the name on Settings, the address on
                                      // Online
    std::string address_;             // the join address, kept for the next visit
    PointerState pointer_{.wasDown = true}; // a button held as the flow starts (back from a match) is not a click
};

} // namespace kr::game
