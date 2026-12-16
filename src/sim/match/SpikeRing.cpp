// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Spike Ring's handling and the rams (M3 Task 5, D8; M6 D14's Overdrive rams). Its activation and timing are
// fireWeapons' (I2): a spiked kart is one for which spikeActive holds. A ram is collected here and judged in
// applyDamage, shields and Overdrive's immunity included.
#include "core/FpEnv.hpp"
#include "sim/match/MatchPhases.hpp"
#include "sim/match/Weapons.hpp"

#include <cassert>

namespace kr::sim {

HandlingDef spikedHandling(const HandlingDef& h)
{
    assert(core::simFpStateActive());
    const WeaponDef& ring = weaponDef(WeaponKind::SpikeRing);
    HandlingDef s = h;
    s.topSpeed *= ring.speedScale;
    s.boostTopSpeed *= ring.speedScale;
    for (float& radius : s.steerRadius) {
        radius *= ring.steerScale;
    }
    return s;
}

void collectRams(const WorldState& w, uint32_t touchingPairs, std::span<const SimEvent> tickEvents, DamageList& out)
{
    // A spiked kart kills what it touches: lethal, with a full health's amount, so it is also the tick's top attack.
    // So does a kart in Overdrive, except another in Overdrive (M6 D14): two of them only bounce. Its immunity makes it
    // beat a Spike Ring (applyDamage drops the spike's ram).
    const auto ram = [&](uint8_t victim, uint8_t attacker) {
        const KartState& a = w.karts[attacker];
        if (spikeActive(a) || (overdriveActive(a) && !overdriveActive(w.karts[victim]))) {
            out.push({.victim = victim,
                      .attacker = attacker,
                      .amount = kMaxHealth,
                      .cause = DamageCause::Ram,
                      .lethal = true});
        }
    };
    uint32_t bit = 1;
    for (uint8_t i = 0; i < kMaxKarts; ++i) {
        for (uint8_t j = i + 1; j < kMaxKarts; ++j, bit <<= 1) {
            if ((touchingPairs & bit) != 0) {
                ram(j, i);
                ram(i, j);
            }
        }
    }
    // A bump is an attack both ways (spec §3), with no damage: it names the last attacker for a void death's credit.
    for (const SimEvent& e : tickEvents) {
        if (e.kind == EventKind::KartBump) {
            out.push({.victim = e.seatA, .attacker = e.seatB, .amount = 0, .cause = DamageCause::Ram, .lethal = false});
            out.push({.victim = e.seatB, .attacker = e.seatA, .amount = 0, .cause = DamageCause::Ram, .lethal = false});
        }
    }
}

} // namespace kr::sim
