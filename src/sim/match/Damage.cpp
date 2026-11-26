// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Two-phase damage, wrecks and credit (M3 Task 6). A stub until then: the entries are dropped unapplied.
#include "sim/match/MatchPhases.hpp"

namespace kr::sim {

void applyDamage(const MatchRules& /*rules*/, const StepContext& /*ctx*/, WorldState& /*w*/, DamageList& /*damage*/,
                 EventBuffer& /*events*/)
{
}

} // namespace kr::sim
