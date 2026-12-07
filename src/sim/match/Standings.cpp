// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The standings (M3 Task 6; D13).
#include "sim/match/Standings.hpp"

#include <algorithm>
#include <cstddef>

namespace kr::sim {

std::vector<StandingRow> standings(const MatchState& m, std::span<const KartState, kMaxKarts> karts)
{
    std::vector<StandingRow> rows;
    for (std::size_t seat = 0; seat < karts.size(); ++seat) {
        if (karts[seat].active != 0) {
            rows.push_back({static_cast<uint8_t>(seat), 1, m.seats[seat].score, m.seats[seat].deaths});
        }
    }
    // Score down, then deaths up. Equal rows share a rank (competition ranking: 1, 1, 3) and are listed in seat order,
    // which is only their order on the screen.
    const auto better = [](const StandingRow& a, const StandingRow& b) {
        return a.score != b.score ? a.score > b.score : a.deaths < b.deaths;
    };
    std::stable_sort(rows.begin(), rows.end(), better);
    for (std::size_t i = 1; i < rows.size(); ++i) {
        rows[i].rank = better(rows[i - 1], rows[i]) ? static_cast<uint8_t>(i + 1) : rows[i - 1].rank;
    }
    return rows;
}

} // namespace kr::sim
