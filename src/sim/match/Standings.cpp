// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The standings (M3 Task 6). A stub until then: no rows.
#include "sim/match/Standings.hpp"

namespace kr::sim {

std::vector<StandingRow> standings(const MatchState& /*m*/, std::span<const KartState, kMaxKarts> /*karts*/)
{
    return {};
}

} // namespace kr::sim
