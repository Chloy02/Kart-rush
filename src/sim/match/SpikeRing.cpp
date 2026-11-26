// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Spike Ring's handling and the rams (M3 Task 5). Stubs until then: the handling is unchanged and no ram is found.
#include "sim/match/MatchPhases.hpp"

namespace kr::sim {

HandlingDef spikedHandling(const HandlingDef& h)
{
    return h;
}

void collectRams(const WorldState& /*w*/, uint32_t /*touchingPairs*/, std::span<const SimEvent> /*tickEvents*/,
                 DamageList& /*out*/)
{
}

} // namespace kr::sim
