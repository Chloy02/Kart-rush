// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The match's own state, inside WorldState after pairCooldown (D2): rolled back, hashed and snapshotted with the rest,
// and serialised last, so that the first 3,448 bytes of a world are M1's whole world. All-zero at tick 0, and all-zero
// for good with combat off. Plain integers: quantisation copies it as it is. Presentation may include it.
#pragma once

#include "sim/SimTypes.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace kr::sim {

struct SeatScore {
    uint8_t score, deaths, respawnPoint, reserved; // respawnPoint: the spawn chosen at the wreck tick (D9)
    friend bool operator==(const SeatScore&, const SeatScore&) = default;
};

inline constexpr int kMaxLootBoxes = 16;

struct MatchState {
    std::array<SeatScore, kMaxKarts> seats;
    // 0: ready. Otherwise the tick it is ready again, never earlier than the state's own tick: stepLoot writes 0 into
    // a box once it is ready (review minor 1). Entries past the arena's count stay 0.
    std::array<uint32_t, kMaxLootBoxes> lootReadyTick;
    friend bool operator==(const MatchState&, const MatchState&) = default;
};
static_assert(sizeof(MatchState) == 96 && std::is_trivially_copyable_v<MatchState>); // and sizeof(WorldState) == 3,544

[[nodiscard]] constexpr bool lootReady(const MatchState& m, int box, Tick tick)
{
    const uint32_t ready = m.lootReadyTick[static_cast<std::size_t>(box)];
    return ready == 0 || tick >= ready;
}

} // namespace kr::sim
