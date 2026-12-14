// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// ADR-006's BotBrain::think (M4 D1, D2, D8-D12): one bot seat's driver, composing navigation, driving and combat. Its
// view is the server's WorldState plus what the request fixed. One per bot seat; not copyable; used by one thread.
// Task 1 writes the stub; Task 6 the brain.
#pragma once

#include "bots/NavGraph.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/tools/BotHook.hpp"

#include <cstdint>
#include <memory>

namespace kr::bots {

class BotBrain {
  public:
    BotBrain(std::shared_ptr<const NavGraph> graph, const sim::BotRequest& request);
    BotBrain(const BotBrain&) = delete;
    BotBrain& operator=(const BotBrain&) = delete;

    // The input for planTick, from the server's state 12 ticks earlier (D1, D2). Holds ScopedSimFpState. Neutral for
    // an inactive or wrecked seat, and once planTick >= matchTicks with combat on.
    [[nodiscard]] sim::InputCmd think(const sim::WorldState& w, uint8_t seat, sim::Tick planTick);

    enum class Goal : uint8_t { None, Box, Target, Ram, Recover };
    [[nodiscard]] Goal goal() const;      // tests and debugging only
    [[nodiscard]] uint8_t target() const; // kNoSeat when none
    [[nodiscard]] int box() const;        // -1 when none

  private:
    NavQuery nav_; // the brain's own: Detour's query object is not thread-safe
};

} // namespace kr::bots
