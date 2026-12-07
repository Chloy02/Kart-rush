// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/app/FireEdges.hpp"

#include <cstdint>

namespace kr::game {

sim::InputCmd FireEdges::next(sim::InputCmd levels, bool pressLatched)
{
    const bool level = (levels.buttons & sim::kFireHeld) != 0;
    const bool press = pressLatched || (level && !held_);
    sim::InputCmd out = levels;
    out.buttons = 0;
    out.charge = 0;
    if (held_ && (press || !level)) {
        out.buttons = sim::kFireReleased;
        out.charge = charge_;
        held_ = false;
    }
    if (press) {
        out.buttons = static_cast<uint8_t>(out.buttons | sim::kFirePressed | sim::kFireHeld);
        held_ = true;
        charge_ = 1;
    } else if (held_) {
        out.buttons = sim::kFireHeld;
        charge_ = charge_ < 255 ? static_cast<uint8_t>(charge_ + 1) : charge_;
    }
    return out;
}

} // namespace kr::game
