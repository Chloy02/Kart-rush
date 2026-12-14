// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// kartrush --sim-match: a headless match of scripted clients against a MatchServer over the loopback transport, with
// its statistics as JSON (Task 22a). Takes the arguments that follow the mode flag and returns the process's exit code.
// `bots` makes the seats of --bot-skill (M4 D14: main.cpp passes bots::botFactory()).
#pragma once

#include "sim/tools/BotHook.hpp"

#include <span>
#include <string_view>

namespace kr::net {

[[nodiscard]] int runSimMatch(std::span<const std::string_view> args, const sim::BotFactory& bots = {});

} // namespace kr::net
