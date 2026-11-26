// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The match's standings (D13): score down, deaths up, otherwise shared. Presentation may include it (M3 Task 6).
#pragma once

#include "sim/SimTypes.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchState.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace kr::sim {

struct StandingRow {
    uint8_t seat, rank, score, deaths; // rank 1-based; equal rows share a rank
};

// One row per active seat, best first.
[[nodiscard]] std::vector<StandingRow> standings(const MatchState& m, std::span<const KartState, kMaxKarts> karts);

} // namespace kr::sim
