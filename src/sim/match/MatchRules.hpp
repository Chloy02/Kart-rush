// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The match's rules as data (spec §3; D1, D3): set on both ends, the server's and every client's Simulation, and never
// on the wire (M5 puts the match length in Welcome). Presentation may include it.
#pragma once

#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/match/Weapons.hpp"

#include <array>
#include <cstdint>

namespace kr::sim {

struct MatchRules {
    bool combat = false; // false: M1's test range, byte for byte (D1)
    // The match runs from tick 0, the server's clock starting at the match start, and is over when tick >= matchTicks.
    uint32_t matchTicks = 180 * kTickHz;
    uint16_t respawnTicks = 3 * kTickHz, shieldTicks = 2 * kTickHz, attackCreditTicks = 3 * kTickHz;
    uint16_t lootRespawnTicks = 6 * kTickHz;
    float lootPickupRadius = 1.8f;                                    // m, from the loot point
    std::array<uint8_t, kWeaponKinds> lootWeights{0, 25, 35, 25, 15}; // indexed by WeaponKind (D11)
};

// M6 D16: all 8 weapons from the boxes, summing to 100. Opt-in, through v1MatchRules: MatchRules{} keeps M3's table,
// the goldens' rules, in which kinds 5-8 weigh 0 (M6 D7).
inline constexpr std::array<uint8_t, kWeaponKinds> kV1LootWeights{0, 14, 18, 14, 10, 12, 12, 8, 12};

// v1's rules (M6 D16): combat on, kV1LootWeights and a match of matchSeconds; the rest is MatchRules{}'s. Online, both
// ends take their rules from net::onlineRules, which returns this from M6 Task 15 on.
[[nodiscard]] constexpr MatchRules v1MatchRules(uint32_t matchSeconds = 180)
{
    MatchRules rules;
    rules.combat = true;
    rules.matchTicks = matchSeconds * kTickHz;
    rules.lootWeights = kV1LootWeights;
    return rules;
}

// After the end (D3): neutral inputs, and no fire, damage, pickups or respawns; the karts coast to rest.
[[nodiscard]] constexpr bool matchOver(const WorldState& w, const MatchRules& r)
{
    return r.combat && w.tick >= r.matchTicks;
}

} // namespace kr::sim
