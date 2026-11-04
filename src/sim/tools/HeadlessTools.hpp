// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The simulation's headless tools, behind kartrush's command-line modes (src/game/main.cpp). Each takes the arguments
// that follow its mode flag and returns the process's exit code. net/tools/SimMatch.hpp has the third mode.
#pragma once

#include <span>
#include <string_view>

namespace kr::sim {

// kartrush --handling-test: the handling scenarios, with their results as JSON (Task 24).
[[nodiscard]] int runHandlingTest(std::span<const std::string_view> args);

// kartrush --bench-sim: times the simulation step (Task 23).
[[nodiscard]] int runSimBench(std::span<const std::string_view> args);

} // namespace kr::sim
