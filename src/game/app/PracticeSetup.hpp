// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the practice setup page chooses (M6 D24): MenuFlow returns it, and the practice screen is made from it. Declared
// here once; Screens.hpp includes this header and never redeclares it (review B2).
#pragma once

#include "sim/tools/BotHook.hpp" // sim::BotLevel

#include <cstdint>

// Opaque here, so this header needs nothing of sim/world/Arenas.hpp; that header gives the values.
namespace kr::sim {
enum class ArenaId : uint8_t;
} // namespace kr::sim

namespace kr::game {

struct PracticeSetup {
    sim::ArenaId arena{1}; // 1: Lava Isle (v1.1 P0-4: the first arena a player meets is a real one)
    int karts = 8;         // the player and 0 to 7 bots
    sim::BotLevel level = sim::BotLevel::Normal;
    int matchSeconds = 180; // 2, 3 or 5 minutes
};

} // namespace kr::game
