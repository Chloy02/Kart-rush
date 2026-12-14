// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The simulation's headless tools, behind kartrush's command-line modes (src/game/main.cpp). Each takes the arguments
// that follow its mode flag and returns the process's exit code. net/tools/SimMatch.hpp has the third mode.
#pragma once

#include "sim/tools/BotHook.hpp"

#include <functional>
#include <span>
#include <string_view>

namespace kr::sim {

// kartrush --handling-test: the handling scenarios, with their results as JSON (Task 24).
[[nodiscard]] int runHandlingTest(std::span<const std::string_view> args);

// kartrush --bench-sim: times the simulation step (Task 23). With `bots` (M4 D17: main.cpp passes
// bots::botFactory()) it also has the open/bots7 row; without, --bots is a usage error.
[[nodiscard]] int runSimBench(std::span<const std::string_view> args, const BotFactory& bots = {});
// The same, with the JSON going to `out` in pieces rather than to standard output.
[[nodiscard]] int runSimBenchTo(std::span<const std::string_view> args,
                                const std::function<void(std::string_view)>& out, const BotFactory& bots = {});

} // namespace kr::sim
