// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Respawns and void deaths (M3 Task 6). Until then a stub that does only the every-tick clean-up, which Task 6 keeps.
#include "core/FpEnv.hpp"
#include "sim/match/MatchPhases.hpp"

#include <cassert>

namespace kr::sim {

void stepMatchFlow(const StepContext& ctx, WorldState& w, EventBuffer& /*events*/)
{
    assert(core::simFpStateActive());
    const MatchRules& rules = rulesOf(ctx);
    // Every tick, after the end too (review minor 1): an attack older than the credit window is forgotten, so every
    // age the wire carries stays small. lastAttacker -1 always has lastAttackTick 0.
    for (KartState& k : w.karts) {
        if (k.active != 0 && k.lastAttacker >= 0 && w.tick - k.lastAttackTick > rules.attackCreditTicks) {
            k.lastAttacker = -1;
            k.lastAttackTick = 0;
        }
    }
}

} // namespace kr::sim
