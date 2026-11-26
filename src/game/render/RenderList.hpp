// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the renderer draws this frame, in our own types: PracticeScreen fills it between pumps (rule P5), and the
// renderer never reads the simulation. Task 9 adds the builder.
#pragma once

#include "core/Pose.hpp"

#include <cstdint>
#include <vector>

namespace kr::game {

struct KartDraw {
    core::Pose pose;
    uint8_t seat = 0;
};

struct RenderList {
    std::vector<KartDraw> karts;
}; // M3 adds entities and particles

} // namespace kr::game
