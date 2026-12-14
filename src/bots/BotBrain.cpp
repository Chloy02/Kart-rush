// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Task 1's stub (M4): neutral input, no goal. Task 6 replaces it.
#include "bots/BotBrain.hpp"

#include <utility>

namespace kr::bots {

BotBrain::BotBrain(std::shared_ptr<const NavGraph> graph, const sim::BotRequest&) : nav_(std::move(graph)) {}

sim::InputCmd BotBrain::think(const sim::WorldState&, uint8_t, sim::Tick)
{
    return {};
}

BotBrain::Goal BotBrain::goal() const
{
    return Goal::None;
}

uint8_t BotBrain::target() const
{
    return sim::kNoSeat;
}

int BotBrain::box() const
{
    return -1;
}

} // namespace kr::bots
