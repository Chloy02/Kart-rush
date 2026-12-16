// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The title and every menu under it (M6 D24): MenuFlow's pages (practice setup, settings, garage, credits) drawn over
// a turntable, your kart turning at Proving Grounds' first spawn in its look, or in the garage's choice while on that
// page. The screen acts on the flow's intents: practice and the online screens replace it, settings are applied, an
// equipped look goes into the profile, and Quit quits. Settings and look are saved once their page is left, and when
// the title goes (review M3: a save is 3 fsyncs, too many for every arrow press). The menu music plays, and the UI
// sounds.
#include "game/app/App.hpp"
#include "game/app/ChaseCamera.hpp"
#include "game/app/Input.hpp"
#include "game/app/LaunchOptions.hpp"
#include "game/app/Screen.hpp"
#include "game/audio/Sfx.hpp"
#include "game/render/ArenaMesh.hpp"
#include "game/render/KartMesh.hpp"
#include "game/render/RenderList.hpp"
#include "game/render/Renderer.hpp"
#include "game/screens/Screens.hpp"
#include "game/ui/Menu.hpp"
#include "game/ui/MenuFlow.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <array>
#include <cmath>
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

// This frame's menu move, from the Menu actions' edges; the first wins.
MenuNav navFrom(const Input& in)
{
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

class TitleScreen final : public Screen {
  public:
    explicit TitleScreen(App& app)
        : app_(app), flow_(app.settings(), app.profile()), spot_(sim::provingGrounds().spawns[0])
    {
        if (SfxBank* const sfx = app_.sfx(); sfx != nullptr) {
            sfx->setMusic(MusicTrack::Menu);
        }
        showKart(flow_.look());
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
        const MenuStep step = flow_.update(navFrom(in), capturing ? in.keyPressed() : KeyCode{0},
                                           capturing ? std::string_view(in.typed()) : std::string_view{});
        if (SfxBank* const sfx = app_.sfx(); sfx != nullptr && step.sound) {
            sfx->play(*step.sound, 0.5f, 1.0f);
        }
        std::visit([this](const auto& intent) { act(intent); }, step.intent);
        if (left_) {
            return;
        }
        saveLeft(false);
        const KartLook look = flow_.page() == MenuPage::Garage ? flow_.garageLook() : flow_.look();
        if (look != shown_) {
            showKart(look);
        }
        yawRad_ = std::fmod(yawRad_ + 0.6f * dtSeconds, 6.2831853f);
    }

    void draw() override
    {
        const int w = GetRenderWidth(), h = GetRenderHeight();
        if (left_) {
            // The next screen has initialised the renderer with its own arena: not drawn from here.
            ClearBackground(Color{18, 16, 30, 255});
        } else {
            const bool hidden = IsWindowMinimized(); // as PracticeScreen: the renderer skips 0 x 0
            const float aspect = h > 0 ? static_cast<float>(w) / static_cast<float>(h) : 16.0f / 9.0f;
            const sim::HandlingDef handling{};
            const core::Vec3 kart{spot_.ground.x, spot_.ground.y + sim::rideHeight(handling), spot_.ground.z};
            RenderList list;
            list.karts.push_back(KartDraw{{kart, sim::yawRotation(spot_.yawRad + yawRad_)}, 0});
            app_.renderer().drawWorld(list, turntableView(kart, aspect), hidden ? 0 : w, hidden ? 0 : h);
        }
        drawMenu(flow_.menu(), GetScreenWidth(), GetScreenHeight());
    }

    // page: the menu page shown; capturing: a key or the name is being captured.
    [[nodiscard]] std::string telemetry() const override
    {
        return std::string("{\"page\":\"") + pageName(flow_.page()) +
               "\",\"capturing\":" + (flow_.capturing() ? "true" : "false") + "}";
    }

  private:
    // In front of the spawn, looking back at the kart; the target is to its right, so that the kart stands left of
    // the centred menu panel, at about -0.74 of the screen's half width whatever the aspect.
    [[nodiscard]] CameraView turntableView(core::Vec3 kart, float aspect) const
    {
        constexpr float kDistance = 7.0f, kFovy = 55.0f, kHalfFovyTan = 0.5206f; // tan(27.5 degrees)
        const float s = std::sin(spot_.yawRad), c = std::cos(spot_.yawRad);
        const core::Vec3 forward{s, 0.0f, c}, right{c, 0.0f, -s}; // the camera's right, looking back along -forward
        const float offset = kDistance * 0.74f * kHalfFovyTan * aspect;
        CameraView view;
        view.eye = kart + forward * kDistance + core::Vec3{0.0f, 1.6f, 0.0f};
        view.target = kart + right * offset + core::Vec3{0.0f, 0.3f, 0.0f};
        view.fovyDegrees = kFovy;
        return view;
    }

    // The renderer with Proving Grounds and one kart, seat 0's, in `look` (D23: a new look is a new mesh).
    void showKart(KartLook look)
    {
        shown_ = look;
        const std::array<MeshData, 1> karts{buildKartMesh(sim::HandlingDef{}, 0, look)};
        std::string error;
        if (!app_.renderer().init(renderSettingsFrom(app_.options()), buildArenaVisual(sim::provingGrounds()), karts,
                                  error)) {
            app_.fail("the renderer could not start: " + error); // logs it; run() shows it and exits 4
        }
    }

    void act(std::monostate /*nothing*/) {}

    void act(const StartPractice& start) { leave(makePracticeScreen(app_, start.setup)); }

    void act(OpenHost /*host*/)
    {
        leave(makeOnlineScreen(app_, OnlineChoice{true, {}, app_.options().name, flow_.look()}));
    }

    void act(OpenJoin /*join*/) // the LAN's rooms
    {
        leave(makeOnlineScreen(app_, OnlineChoice{false, {}, app_.options().name, flow_.look()}));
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
    sim::SpawnPoint spot_;
    KartLook shown_{};
    float yawRad_ = 0.0f;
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
