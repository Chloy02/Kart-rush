// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The one source of an online match's rules (M5 review I1): the Room's MatchConfig, NetClient's and LocalMatch's
// online ClientConfig all come from it, so the server and every client run the same rules. M6 Task 15 changed only
// the body, to v1's rules (M6 D16).
#pragma once

#include "net/model/Wire.hpp"
#include "sim/match/MatchRules.hpp"

namespace kr::net {

// v1's rules (sim::v1MatchRules: all 8 weapons from the boxes), with combat and matchTicks as StartMatch says.
[[nodiscard]] sim::MatchRules onlineRules(const StartMatch& start);

} // namespace kr::net
