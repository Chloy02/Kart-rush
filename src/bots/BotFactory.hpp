// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The one real bot factory (M4 D14, D20). A process-wide cache, behind a mutex, keyed by (ArenaDef::name,
// HandlingDef::chassisRadius): an arena's NavGraph is built on the first request for that key, on the thread that sets
// the match up, and shared with every later bot of any factory. Each bot gets its own BotBrain (and NavQuery).
#pragma once

#include "bots/BotBrain.hpp"
#include "bots/NavGraph.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/tools/BotHook.hpp"
#include "sim/world/ArenaDef.hpp"

#include <cstdint>
#include <memory>

namespace kr::bots {

// The SeatDriver that botFactory() makes. It holds the brain by shared_ptr, so a std::function copy shares the brain,
// never forks it. A test reaches the brain through SeatDriver::target<BotDriver>().
struct BotDriver {
    std::shared_ptr<BotBrain> brain;
    sim::InputCmd operator()(const sim::WorldState& w, uint8_t seat, sim::Tick planTick) const
    {
        return brain->think(w, seat, planTick);
    }
};

// Builds the graph on the first call for (arena.name, h.chassisRadius), then returns that one. Thread-safe; a build
// that throws caches nothing.
[[nodiscard]] std::shared_ptr<const NavGraph> sharedNavGraph(const sim::ArenaDef& arena, const sim::HandlingDef& h);
// Its bots' graphs come from sharedNavGraph. A request with no arena throws std::invalid_argument.
[[nodiscard]] sim::BotFactory botFactory();

} // namespace kr::bots
