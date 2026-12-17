// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The title and every menu under it (M6 D24, v1.1): MenuFlow's pages drawn as a left column over a live scene
// (AttractScene: a bots' match on another arena, your kart on a turntable right of the column, in its look, or in the
// garage's choice while on that page), the PLAY page's arena cards showing ArenaPreviews' pictures. The keys, the pad
// and the mouse drive the pages; the prompts follow the device used last. The screen acts on the flow's intents:
// practice and the online screens replace it, settings are applied, an equipped look goes into the profile, and Quit
// quits. Settings and look are saved once their page is left, and when the title goes (review M3: a save is 3 fsyncs,
// too many for every arrow press). The menu music plays, and the UI sounds on every move and press.
#include "game/app/App.hpp"
#include "game/app/Input.hpp"
#include "game/app/LaunchOptions.hpp"
#include "game/app/Screen.hpp"
#include "game/audio/Sfx.hpp"
#include "game/save/Progression.hpp"
#include "game/screens/AttractScene.hpp"
#include "game/screens/Screens.hpp"
#include "game/ui/Menu.hpp"
#include "game/ui/MenuFlow.hpp"
#include "sim/world/Arenas.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <raylib.h>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace kr::game {

namespace {

const char* pageName(MenuPage p)
{
    switch (p) {
    case MenuPage::Title:
        return "title";
    case MenuPage::Practice:
        return "practice";
    case MenuPage::Online:
        return "online";
    case MenuPage::Settings:
        return "settings";
    case MenuPage::Video:
        return "video";
    case MenuPage::Audio:
        return "audio";
    case MenuPage::Controls:
        return "controls";
    case MenuPage::Garage:
        return "garage";
    case MenuPage::Credits:
        return "credits";
    case MenuPage::Count:
        break;
    }
    return "unknown";
}

// This frame's menu move, from the Menu actions' edges; the first wins. In a text field, only its own Select and Back
// (v1.2, review I2): Space and Backspace reach it as typing, in Input::typed().
MenuNav navFrom(const Input& in, bool typing)
{
    if (typing) {
        return in.pressed(Action::FieldSelect) ? MenuNav::Select
               : in.pressed(Action::FieldBack) ? MenuNav::Back
                                               : MenuNav::None;
    }
    constexpr std::array<std::pair<Action, MenuNav>, 6> kMoves{{{Action::MenuUp, MenuNav::Up},
                                                                {Action::MenuDown, MenuNav::Down},
                                                                {Action::MenuLeft, MenuNav::Left},
                                                                {Action::MenuRight, MenuNav::Right},
                                                                {Action::MenuSelect, MenuNav::Select},
                                                                {Action::MenuBack, MenuNav::Back}}};
    for (const auto& [action, nav] : kMoves) {
        if (in.pressed(action)) {
            return nav;
        }
    }
    return MenuNav::None;
}

// The scene's seed: fixed under --fixed-step, so that test runs and their screenshots repeat; else a new arena each
// launch.
uint64_t sceneSeed(const App& app)
{
    return app.options().fixedStep ? 1u
                                   : static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
}

// The arena cards' pictures, drawn on the first title's first frame and kept for the process's life, so that a title
// after a match does not draw them again. Never freed: the GL context's end frees their textures, as the menu font's.
// shortcut: one window per process, as App has; a second window would need them drawn again.
const ArenaPreviews& arenaPreviews(App& app)
{
    static const ArenaPreviews* const previews = new ArenaPreviews(app);
    return *previews;
}

class TitleScreen final : public Screen {
  public:
    explicit TitleScreen(App& app) : app_(app), flow_(app.settings(), app.profile()), scene_(app, sceneSeed(app))
    {
        if (SfxBank* const sfx = app_.sfx(); sfx != nullptr) {
            sfx->setMusic(MusicTrack::Menu);
        }
    }
    ~TitleScreen() override { saveLeft(true); } // leaving for a match, quitting, or the window closed
    TitleScreen(const TitleScreen&) = delete;
    TitleScreen& operator=(const TitleScreen&) = delete;

    [[nodiscard]] const char* name() const override { return "title"; }

    void update(float dtSeconds) override
    {
        if (left_) {
            return; // the next screen takes over at the end of this frame
        }
        const Input& in = app_.input();
        const bool capturing = flow_.capturing();
        run(flow_.update(navFrom(in, flow_.typing()), capturing ? in.keyPressed() : KeyCode{0},
                         capturing ? std::string_view(in.typed()) : std::string_view{}));
        if (left_) {
            return;
        }
        const DeviceState& d = in.state();
        run(flow_.pointer(layoutOf(flow_.menu()), {d.mouseX, d.mouseY, d.mouseMoved, d.mouseLeft}));
        if (left_) {
            return;
        }
        saveLeft(false);
        if (flow_.page() != page_) {
            changePage(motion_, flow_.menu(page_), layoutOf(flow_.menu(page_)));
            page_ = flow_.page();
        }
        stepMotion(motion_, flow_.menu(), dtSeconds);
        scene_.showLook(flow_.page() == MenuPage::Garage ? flow_.garageLook() : flow_.look());
        scene_.update(dtSeconds);
    }

    void draw() override
    {
        if (left_) {
            // The next screen has initialised the renderer with its own arena: not drawn from here.
            ClearBackground(Color{18, 16, 30, 255});
        } else {
            // Here, not in the constructor, which a match's last update calls while the renderer is still its: drawing
            // the previews initialises it with each arena in turn. Before the scene's draw, which initialises it again.
            previews_ = &arenaPreviews(app_);
            scene_.draw();
        }
        drawMenu(flow_.menu(), layoutOf(flow_.menu()), motion_, chrome(),
                 [this](int card, UiRect where, uint8_t alpha) {
                     return previews_ != nullptr &&
                            previews_->draw(static_cast<sim::ArenaId>(card), where, static_cast<float>(alpha) / 255.0f);
                 });
    }

    // page: the menu page shown; capturing: a key or the name is being captured; renderer_inits: the renderer's
    // init() calls so far (v1.2, review I1: the garage's look changes add none).
    [[nodiscard]] std::string telemetry() const override
    {
        return std::string("{\"page\":\"") + pageName(flow_.page()) +
               "\",\"capturing\":" + (flow_.capturing() ? "true" : "false") +
               ",\"renderer_inits\":" + std::to_string(app_.renderer().inits()) + "}";
    }

  private:
    [[nodiscard]] static MenuLayout layoutOf(const Menu& m)
    {
        const int w = GetScreenWidth(), h = GetScreenHeight();
        return layoutMenu(m, w, h, menuScale(w, h));
    }

    // The profile chip (the level's XP from Progression's rule: level L at 50 L (L - 1)), the prompts' device and mode.
    [[nodiscard]] MenuChrome chrome() const
    {
        MenuChrome c;
        c.player = flow_.settings().name;
        const uint32_t xp = app_.profile().xp;
        c.level = levelForXp(xp);
        const auto start = [](int level) {
            return 50u * static_cast<uint32_t>(level) * static_cast<uint32_t>(level - 1);
        };
        if (c.level == levelForXp(std::numeric_limits<uint32_t>::max())) {
            c.xp = 1.0f;
            c.xpText = "Top level";
        } else {
            const uint32_t into = xp - start(c.level), span = start(c.level + 1) - start(c.level);
            c.xp = static_cast<float>(into) / static_cast<float>(span);
            c.xpText = std::to_string(into) + " / " + std::to_string(span) + " XP";
        }
        c.gamepad = app_.input().lastDevice() == Device::Gamepad;
        c.typing = flow_.typing();
        c.binding = flow_.capturing() && !flow_.typing();
        c.reducedMotion = flow_.settings().reducedMotion;
        return c;
    }

    void run(const MenuStep& step)
    {
        if (SfxBank* const sfx = app_.sfx(); sfx != nullptr && step.sound) {
            sfx->play(*step.sound, 0.5f, 1.0f);
        }
        std::visit([this](const auto& intent) { act(intent); }, step.intent);
    }

    void act(std::monostate /*nothing*/) {}

    void act(const StartPractice& start) { leave(makePracticeScreen(app_, start.setup)); }

    void act(OpenHost /*host*/)
    {
        leave(makeOnlineScreen(app_, OnlineChoice{true, {}, app_.options().name, flow_.look()}));
    }

    void act(const OpenJoin& join) // an address, or with none the LAN's rooms
    {
        leave(makeOnlineScreen(app_, OnlineChoice{false, join.address, app_.options().name, flow_.look()}));
    }

    void act(const ApplySettings& apply)
    {
        app_.settings() = apply.settings;
        app_.applySettings();
        settingsPage_ = flow_.page();
    }

    void act(const EquipLook& equip)
    {
        app_.profile().look = equip.look;
        lookPage_ = flow_.page();
    }

    // Saves the settings or the look edited on a page that is no longer shown; with `all`, whatever is unsaved.
    void saveLeft(bool all)
    {
        if (settingsPage_ && (all || flow_.page() != *settingsPage_)) {
            app_.saveSettings();
            settingsPage_.reset();
        }
        if (lookPage_ && (all || flow_.page() != *lookPage_)) {
            app_.saveProfile();
            lookPage_.reset();
        }
    }

    void act(Quit /*quit*/) { app_.quit(); }

    void leave(std::unique_ptr<Screen> next)
    {
        app_.setScreen(std::move(next));
        left_ = true;
    }

    App& app_;
    MenuFlow flow_;
    AttractScene scene_;
    const ArenaPreviews* previews_ = nullptr; // arenaPreviews(), once this screen has drawn
    MenuMotion motion_;
    MenuPage page_ = MenuPage::Title; // the page motion_ is showing
    bool left_ = false;
    std::optional<MenuPage> settingsPage_, lookPage_; // where unsaved settings or an unsaved look were edited
};

} // namespace

std::unique_ptr<Screen> makeTitleScreen(App& app)
{
    return std::make_unique<TitleScreen>(app);
}

bool quitsToTitle(const LaunchOptions& o)
{
    return !o.practice && !o.host && !o.join && !o.autodrive && o.script.empty();
}

} // namespace kr::game
