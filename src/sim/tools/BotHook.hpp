// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The seam between the headless tools and kr_bots (M4 D14). The spec's map has `bots` depending on `sim-match`, so a
// tool in kr_sim or kr_net can only receive bots, never make them: main.cpp hands it bots::botFactory(), and nothing
// under src/sim or src/net includes bots/ (rule P10).
#pragma once

#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/match/MatchRules.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>

namespace kr::sim {

struct ArenaDef;

// One server-side seat's driver: the input for planTick, from the world as it is now. The same type as net::SeatBrain.
using SeatDriver = std::function<InputCmd(const WorldState&, uint8_t seat, Tick planTick)>;

enum class BotLevel : uint8_t { Easy = 0, Normal = 1, Hard = 2 };

[[nodiscard]] inline std::string_view botLevelName(BotLevel level)
{
    switch (level) {
    case BotLevel::Easy:
        return "easy";
    case BotLevel::Normal:
        return "normal";
    case BotLevel::Hard:
        return "hard";
    }
    return "?";
}

// "easy", "normal" or "hard", exactly; anything else is no level.
[[nodiscard]] inline std::optional<BotLevel> parseBotLevel(std::string_view name)
{
    for (const BotLevel level : {BotLevel::Easy, BotLevel::Normal, BotLevel::Hard}) {
        if (name == botLevelName(level)) {
            return level;
        }
    }
    return std::nullopt;
}

struct BotRequest {
    const ArenaDef* arena = nullptr; // read during the call only
    HandlingDef handling{};
    MatchRules rules{};
    uint64_t matchSeed = 1;
    uint8_t seat = 0;
    uint8_t botMask = 0; // bit s: seat s is a bot; every other active seat is a human (D10)
    BotLevel level = BotLevel::Normal;
};

// Makes one seat's driver, on the thread that sets the match up, never inside a tick.
using BotFactory = std::function<SeatDriver(const BotRequest&)>;

} // namespace kr::sim
