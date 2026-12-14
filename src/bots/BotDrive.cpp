// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Task 1's stub (M4): neutral input. Task 3 replaces it.
#include "bots/BotDrive.hpp"

namespace kr::bots {

sim::InputCmd drive(const sim::KartState&, sim::Tick, const sim::HandlingDef&, const BotSkillDef&, const DriveTarget&,
                    DriveMemory&)
{
    return {};
}

int8_t coarseSteer(float, int8_t)
{
    return 0;
}

} // namespace kr::bots
