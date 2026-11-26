// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the renderer draws this frame, in our own types: PracticeScreen fills it between pumps (rule P5), and the
// renderer never reads the simulation.
#pragma once

#include "core/Pose.hpp"
#include "sim/SimTypes.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace kr::game {

struct KartDraw {
    core::Pose pose;
    uint8_t seat = 0;
};

struct RenderList {
    std::vector<KartDraw> karts;
}; // M3 adds entities and particles

// A seat's pose to draw (PredictedClient::renderPose), and whether the seat holds a kart.
struct SeatPose {
    bool active = false;
    core::Pose pose;
};

// One KartDraw per active seat, in seat order. A pose with a non-finite component is left out, and logged once.
[[nodiscard]] RenderList buildRenderList(std::span<const SeatPose, sim::kMaxKarts> seats);

} // namespace kr::game
