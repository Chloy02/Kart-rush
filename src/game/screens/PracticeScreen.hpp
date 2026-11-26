// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Practice (spec §3): you and the scripted karts in a local match (LocalMatch), seen from behind your kart. Each frame
// it hands the match your input, pumps it once, and then, between pumps (rule P5), reads where the karts are.
#pragma once

#include "game/app/ChaseCamera.hpp"
#include "game/app/LocalMatch.hpp"
#include "game/app/Screen.hpp"
#include "game/render/RenderList.hpp"
#include "sim/SimTypes.hpp"
#include "sim/world/ArenaDef.hpp"

#include <array>
#include <string>

namespace kr::game {

class App;

class PracticeScreen final : public Screen {
  public:
    explicit PracticeScreen(App& app);

    [[nodiscard]] const char* name() const override { return "practice"; }
    void update(float dtSeconds) override;
    void draw() override;
    // synced, seat, tick, active, x, y, z and speed (the own kart's, as predicted), karts_active, corrections, resyncs
    // and stalls.
    [[nodiscard]] std::string telemetry() const override;
    // Stops the match. client_owner_thread_violations, server_owner_thread_violations, and spawn: the own seat's spawn
    // point as [x, z, yaw], which the drive smoke measures from.
    [[nodiscard]] std::string finish() override;
    [[nodiscard]] bool ready() const override;

  private:
    App& app_;
    LocalMatch match_;
    std::array<sim::SpawnPoint, sim::kMaxKarts> spawns_{};
    ChaseCamera camera_;
    CameraView view_;
    RenderList list_;
    bool paused_ = false;
};

} // namespace kr::game
