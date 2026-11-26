// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/screens/PracticeScreen.hpp"

#include "core/Log.hpp"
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
        KR_LOG_ERROR("practice: the renderer could not start: %s", error.c_str());
        app_.quit();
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

    // Between pumps (rule P5): each active kart at the client's smoothed position with its predicted rotation. Task 9
    // switches to the interpolated renderPose.
    const net::PredictedClient& client = match_.client();
    const sim::WorldState& world = client.predicted();
    list_.karts.clear();
    for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        if (world.karts[seat].active != 0) {
            list_.karts.push_back({{client.renderPosition(seat), world.karts[seat].orientation}, seat});
        }
    }
    // The camera follows your kart, and your spawn point until the kart is in the match.
    const sim::KartState& own = world.karts[kOwnSeat];
    const sim::SpawnPoint& spawn = spawns_[kOwnSeat];
    const core::Pose follow = own.active != 0 ? core::Pose{client.renderPosition(kOwnSeat), own.orientation}
                                              : core::Pose{spawn.ground, sim::yawRotation(spawn.yawRad)};
    view_ = camera_.update(follow, dtSeconds);
}

void PracticeScreen::draw()
{
    app_.renderer().drawWorld(list_, view_, GetRenderWidth(), GetRenderHeight());
    HudModel hud;
    hud.fps = app_.fps();
    hud.synced = match_.client().synced();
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
           ",\"z\":" + number(own.position.z) + ",\"speed\":" + number(length(own.velocity)) +
           ",\"karts_active\":" + std::to_string(active) + ",\"corrections\":" + std::to_string(stats.corrections) +
           ",\"resyncs\":" + std::to_string(stats.resyncs) + ",\"stalls\":" + std::to_string(stats.stalls) + "}";
}

std::string PracticeScreen::finish()
{
    match_.stop();
    const sim::SpawnPoint& spawn = spawns_[kOwnSeat];
    return "{\"client_owner_thread_violations\":" + std::to_string(match_.clientOwnerThreadViolations()) +
           ",\"server_owner_thread_violations\":" + std::to_string(match_.serverOwnerThreadViolations()) +
           ",\"spawn\":[" + number(spawn.ground.x) + "," + number(spawn.ground.z) + "," + number(spawn.yawRad) + "]}";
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
