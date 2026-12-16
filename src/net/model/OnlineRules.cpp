// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/model/OnlineRules.hpp"

namespace kr::net {

sim::MatchRules onlineRules(const StartMatch& start)
{
    sim::MatchRules rules = sim::v1MatchRules();
    rules.combat = start.combat;
    rules.matchTicks = start.matchTicks;
    return rules;
}

} // namespace kr::net
