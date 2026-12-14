// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "bots/BotSkill.hpp"

#include <array>
#include <cstddef>

namespace kr::bots {

namespace {

// Indexed by BotLevel. The reaction is on top of the 12-tick plan's 200 ms floor: easy +200 ms, normal +100, hard +0.
constexpr std::array<BotSkillDef, 3> kSkills{{
    {12, 0.17f, false, 0.93969262f, 15.0f, false, 8.0f, true, 0.55f},
    {6, 0.087f, true, 0.98480775f, 22.0f, true, 12.0f, false, 0.70f},
    {0, 0.026f, true, 0.99452190f, 28.0f, true, 15.0f, false, 0.85f},
}};

} // namespace

const BotSkillDef& botSkill(sim::BotLevel level)
{
    return kSkills.at(static_cast<std::size_t>(level));
}

} // namespace kr::bots
