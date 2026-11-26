// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// All of the simulation's state, and nothing else (ADR-002 rule 1): fixed-width fields and fixed-size arrays, no heap,
// no padding, trivially copyable, so that rollback is a copy and the state hash reads serialised bytes. Diagnostics
// never live here.
//
// Empty slots are canonical: an inactive kart, and every entity slot at or beyond entityCount, is all-zero bytes, so
// two equal worlds always serialise to equal bytes. Worlds start from emptyWorld(); clearKart and despawning zero-fill.
#pragma once

#include "sim/SimTypes.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchState.hpp"
#include "sim/world/EntityState.hpp"

#include <array>
#include <cstdint>
#include <type_traits>

namespace kr::sim {

// The simulation's PCG stream (core::Rng's initSeq). Bots draw from other streams, so they never disturb this one
// (ADR-006).
inline constexpr uint64_t kSimRngStream = 0x4B52;

struct WorldState {
    Tick tick;
    uint32_t entityCount;      // live entities fill [0, entityCount), sorted by id; the rest are all-zero
    uint64_t rngState, rngInc; // core::Rng's raw words; rngInc is always odd
    std::array<KartState, kMaxKarts> karts;
    std::array<EntityState, kMaxEntities> entities;
    // The bump cooldown of each pair, in ticks: symmetric, with a zero diagonal.
    std::array<std::array<uint8_t, kMaxKarts>, kMaxKarts> pairCooldown;
    // M3's match block (D2), last, so the first 3,448 bytes are M1's whole world. All-zero with combat off.
    MatchState match;
};
static_assert(sizeof(WorldState) == 3544 && std::is_trivially_copyable_v<WorldState>);

// All-zero bytes, then the RNG words of core::Rng(matchSeed, kSimRngStream): tick 0, no karts, no entities. Pins the
// simulation's MXCSR for its duration (ADR-002 rule 4).
[[nodiscard]] WorldState emptyWorld(uint64_t matchSeed);

} // namespace kr::sim
