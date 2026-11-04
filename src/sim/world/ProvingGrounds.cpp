// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// PLACEHOLDER (M1 Task 1a), replaced in Task 2 by S1's whole arena. Only the spawn table is final.
#include "sim/world/ProvingGrounds.hpp"

#include <cstddef>

namespace kr::sim {

namespace {

// S1's open-site grid: two rows of four around kOpenX, 6 m apart in x and 12 m apart in z. Computed at compile time,
// so the yaws round the same way whatever the MXCSR of the thread that asks for the arena.
constexpr std::array<SpawnPoint, kMaxKarts> kSpawns = [] {
    std::array<SpawnPoint, kMaxKarts> spawns{};
    for (std::size_t seat = 0; seat < spawns.size(); ++seat) {
        const auto column = static_cast<float>(seat % 4);
        const auto row = static_cast<float>(seat / 4);
        spawns[seat] = {{proving::kOpenX - 9.0f + 6.0f * column, 0.0f, -6.0f + 12.0f * row},
                        0.8f * static_cast<float>(seat)};
    }
    return spawns;
}();

} // namespace

ArenaDef provingGrounds()
{
    ArenaDef arena;
    arena.name = "proving-grounds";
    // A 400 m × 400 m floor, its top face at y = 0.
    arena.parts.emplace_back(BoxPart{{0.0f, -0.5f, 0.0f}, {200.0f, 0.5f, 200.0f}});
    arena.spawns = kSpawns;
    return arena;
}

} // namespace kr::sim
