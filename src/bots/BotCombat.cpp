// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Task 1's stub (M4): no target, no box, no fire, and the target's own position as the aim. Task 4 replaces it.
#include "bots/BotCombat.hpp"

namespace kr::bots {

uint8_t chooseTarget(const sim::WorldState&, uint8_t, uint8_t, const Sight&, const BotSkillDef&, uint8_t)
{
    return sim::kNoSeat;
}

int chooseBox(const sim::WorldState&, uint8_t, std::span<const core::Vec3>, std::span<const float>)
{
    return -1;
}

core::Vec3 rocketAim(const sim::KartState&, const sim::KartState& target, const BotSkillDef&, float)
{
    return target.position;
}

bool wantsFire(const sim::WorldState&, uint8_t, uint8_t, const Sight&, const BotSkillDef&, core::Vec3)
{
    return false;
}

uint8_t fireButtons(bool, const BotSkillDef&, FireMemory&, uint8_t&)
{
    return 0;
}

} // namespace kr::bots
