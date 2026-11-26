// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Loot boxes (M3 Task 7). Until then a stub that does only the every-tick clean-up, which Task 7 keeps.
#include "core/FpEnv.hpp"
#include "sim/match/MatchPhases.hpp"

#include <cassert>
#include <cstdint>

namespace kr::sim {

void stepLoot(const StepContext& /*ctx*/, WorldState& w, EventBuffer& /*events*/)
{
    assert(core::simFpStateActive());
    // Every tick, after the end too (review minor 1): a box whose ready tick has come is written as 0, so a non-zero
    // ready tick is never earlier than the state's own tick.
    for (uint32_t& ready : w.match.lootReadyTick) {
        if (ready != 0 && w.tick >= ready) {
            ready = 0;
        }
    }
}

} // namespace kr::sim
