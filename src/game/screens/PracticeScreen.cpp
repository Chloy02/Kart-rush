// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/screens/PracticeScreen.hpp"

#include "core/Pose.hpp"
#include "core/Vec3.hpp"
#include "game/app/App.hpp"
#include "game/app/Input.hpp"
#include "game/app/InputMap.hpp"
#include "game/render/ArenaMesh.hpp"
#include "game/render/KartMesh.hpp"
#include "game/render/MeshData.hpp"
#include "game/render/Renderer.hpp"
#include "game/screens/Screens.hpp"
#include "game/ui/Hud.hpp"
#include "game/ui/HudLayout.hpp"
#include "net/client/PredictedClient.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <array>
#include <charconv>
#include <cmath>
#include <raylib.h>
#include <system_error>
#include <vector>

namespace kr::game {

namespace {

// The player's seat: the client takes the lowest free one, and the scripted karts hold the rest (LocalMatch).
constexpr uint8_t kOwnSeat = 0;

// A number for the telemetry, in fixed notation through to_chars, never printf's %f (the same digits on Linux and
// MinGW); null if it is not finite, so that the line stays JSON.
std::string number(float value)
{
    std::array<char, 32> text{};
    const auto [end, status] =
        std::to_chars(text.data(), text.data() + text.size(), static_cast<double>(value), std::chars_format::fixed, 3);
    return status == std::errc{} && std::isfinite(value) ? std::string(text.data(), end) : "null";
}

const char* boolean(bool value)
{
    return value ? "true" : "false";
}

} // namespace

PracticeScreen::PracticeScreen(App& app) : app_(app), match_(matchConfigFrom(app.options()))
{
    const sim::ArenaDef arena = sim::provingGrounds();
    spawns_ = arena.spawns;
    const sim::HandlingDef handling{}; // the match's: ClientConfig's and MatchConfig's default
    std::vector<MeshData> karts;
    for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        karts.push_back(buildKartMesh(handling, seat));
    }
    std::string error;
    if (!app_.renderer().init(renderSettingsFrom(app_.options()), buildArenaVisual(arena), karts, error)) {
        app_.fail("the renderer could not start: " + error); // logs it; run() shows it and exits 4
    }
}

void PracticeScreen::update(float dtSeconds)
{
    const Input& input = app_.input();
    if (input.pressed(Action::Pause)) {
        paused_ = !paused_;
    }
    if (paused_ && input.pressed(Action::Quit)) {
        app_.quit();
    }
    // Paused, your kart gets neutral input and the match runs on, as online (D5).
    match_.setLocalInput(paused_ ? sim::InputCmd{} : input.drive());
    match_.pump();

    // Between pumps (rule P5): each seat one tick behind the newest prediction, blended by how far the tick clock has
    // got through the current tick (D10).
    const net::PredictedClient& client = match_.client();
    const sim::WorldState& world = client.predicted();
    const float alpha = client.renderAlpha(match_.nowUs());
    std::array<SeatPose, sim::kMaxKarts> seats{};
    for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        seats[seat] = {world.karts[seat].active != 0, client.renderPose(seat, alpha)};
    }
    list_ = buildRenderList(seats);
    own_ = seats[kOwnSeat];
    // The camera follows your kart, and your spawn point until the kart is in the match.
    const sim::SpawnPoint& spawn = spawns_[kOwnSeat];
    const core::Pose follow = own_.active ? own_.pose : core::Pose{spawn.ground, sim::yawRotation(spawn.yawRad)};
    view_ = camera_.update(follow, dtSeconds);
}

void PracticeScreen::draw()
{
    // Minimised, raylib keeps the last size (its framebuffer callback ignores 0 x 0), so 0 x 0 is passed here, which
    // the renderer skips (review m1).
    const bool hidden = IsWindowMinimized();
    app_.renderer().drawWorld(list_, view_, hidden ? 0 : GetRenderWidth(), hidden ? 0 : GetRenderHeight());
    HudModel hud;
    const net::PredictedClient& client = match_.client();
    hud.fps = app_.fps();
    hud.pingMs = client.stats().srttUs > 0 ? static_cast<int>(client.stats().srttUs / 1000) : -1;
    hud.synced = client.synced();
    hud.paused = paused_;
    drawHud(hud, GetScreenWidth(), GetScreenHeight());
}

std::string PracticeScreen::telemetry() const
{
    const net::PredictedClient& client = match_.client();
    const sim::WorldState& world = client.predicted();
    int active = 0;
    for (const sim::KartState& kart : world.karts) {
        active += kart.active != 0 ? 1 : 0;
    }
    const sim::KartState& own = world.karts[kOwnSeat];
    const net::ClientStats& stats = client.stats();
    return std::string("{\"synced\":") + boolean(client.synced()) + ",\"seat\":" + std::to_string(client.seat()) +
           ",\"tick\":" + std::to_string(client.predictedTick()) + ",\"active\":" + boolean(own.active != 0) +
           ",\"x\":" + number(own.position.x) + ",\"y\":" + number(own.position.y) +
           ",\"z\":" + number(own.position.z) + ",\"speed\":" + number(length(own.velocity)) + ",\"rendered\":[" +
           number(own_.pose.position.x) + "," + number(own_.pose.position.y) + "," + number(own_.pose.position.z) +
           "],\"karts_active\":" + std::to_string(active) + ",\"corrections\":" + std::to_string(stats.corrections) +
           ",\"resyncs\":" + std::to_string(stats.resyncs) + ",\"stalls\":" + std::to_string(stats.stalls) + "}";
}

std::string PracticeScreen::finish()
{
    match_.stop();
    const sim::SpawnPoint& spawn = spawns_[kOwnSeat];
    // The Status panel at the final size, the one drawHud uses (on X11 the framebuffer's), rounded inwards and inset by
    // 1 px: its pixels are the HUD's alone, so test-offscreen.sh compares them exactly across render scales.
    const UiRect panel = hudPanel(HudPanel::Status, GetScreenWidth(), GetScreenHeight());
    const int left = static_cast<int>(std::ceil(panel.x)) + 1;
    const int top = static_cast<int>(std::ceil(panel.y)) + 1;
    const int right = static_cast<int>(std::floor(panel.x + panel.w)) - 1;
    const int bottom = static_cast<int>(std::floor(panel.y + panel.h)) - 1;
    return "{\"client_owner_thread_violations\":" + std::to_string(match_.clientOwnerThreadViolations()) +
           ",\"server_owner_thread_violations\":" + std::to_string(match_.serverOwnerThreadViolations()) +
           ",\"spawn\":[" + number(spawn.ground.x) + "," + number(spawn.ground.z) + "," + number(spawn.yawRad) +
           "],\"hud_status_panel\":[" + std::to_string(left) + "," + std::to_string(top) + "," +
           std::to_string(right - left) + "," + std::to_string(bottom - top) + "]}";
}

bool PracticeScreen::ready() const
{
    return match_.client().synced();
}

std::unique_ptr<Screen> makePracticeScreen(App& app)
{
    return std::make_unique<PracticeScreen>(app);
}

} // namespace kr::game
