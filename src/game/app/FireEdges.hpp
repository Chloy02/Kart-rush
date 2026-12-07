// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Fire's edges for one local seat (M3 D24): the frame gives a level (mapDrive's kFireHeld) and the caller latches
// whether fire went down in any frame since the last tick; next() is called once per predicted tick and turns those
// into kFirePressed, kFireHeld and kFireReleased with the charge, so a tap shorter than a tick still fires. Every
// result is canonical (net::canonicalInput). Headless: no raylib (rule P6).
#pragma once

#include "sim/SimTypes.hpp"

#include <cstdint>

namespace kr::game {

class FireEdges {
  public:
    // levels.buttons carries kFireHeld from this frame; pressLatched is true if fire went down since the last tick.
    // Steer and throttle pass through. A press gives Pressed|Held, each further tick held gives Held, and the first
    // tick up gives Released with the charge: the ticks held, saturating at 255. A press latched while already held
    // (released and pressed again inside one tick) releases the old hold and presses again in the same command.
    [[nodiscard]] sim::InputCmd next(sim::InputCmd levels, bool pressLatched);

  private:
    bool held_ = false;
    uint8_t charge_ = 0;
};

} // namespace kr::game
