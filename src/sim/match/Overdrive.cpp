// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Overdrive's handling, and the choice of handling for phases 1-2 (M6 D14). Its activation and timing are
// fireWeapons'; its immunity is applyDamage's; its rams are collectRams' (M6 Task 11).
#include "core/FpEnv.hpp"
#include "sim/match/MatchPhases.hpp"
#include "sim/match/Weapons.hpp"

#include <cassert>

namespace kr::sim {

HandlingDef overdriveHandling(const HandlingDef& h)
{
    assert(core::simFpStateActive());
    const float scale = weaponDef(WeaponKind::Overdrive).speedScale;
    HandlingDef o = h;
    o.topSpeed *= scale;
    o.boostTopSpeed *= scale;
    return o;
}

HandlingDef handlingFor(const KartState& k, const HandlingDef& h)
{
    if (spikeActive(k)) {
        return spikedHandling(h);
    }
    return overdriveActive(k) ? overdriveHandling(h) : h;
}

} // namespace kr::sim
