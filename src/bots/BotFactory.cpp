// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "bots/BotFactory.hpp"

#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>

namespace kr::bots {

std::shared_ptr<const NavGraph> sharedNavGraph(const sim::ArenaDef& arena, const sim::HandlingDef& h)
{
    // The erosion depends on the chassis radius, so the radius is part of the key. The graphs live as long as the
    // process: play again, and every later match on the arena, reuses them.
    static std::mutex mutex;
    static std::map<std::pair<std::string, float>, std::shared_ptr<const NavGraph>> cache;
    const std::lock_guard lock(mutex);
    std::shared_ptr<const NavGraph>& graph = cache[{arena.name, h.chassisRadius}];
    if (!graph) {
        graph = std::make_shared<const NavGraph>(arena, h);
    }
    return graph;
}

sim::BotFactory botFactory()
{
    return [](const sim::BotRequest& request) -> sim::SeatDriver {
        if (request.arena == nullptr) {
            throw std::invalid_argument("botFactory: the request names no arena");
        }
        return BotDriver{std::make_shared<BotBrain>(sharedNavGraph(*request.arena, request.handling), request)};
    };
}

} // namespace kr::bots
