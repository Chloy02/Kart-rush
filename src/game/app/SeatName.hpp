// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A seat's name on screen (D21): "YOU" for the local seat, otherwise "KART n" with n = seat + 1, until M5's online
// names. The one formatter the kill feed and the HUD use (M3 Tasks 8 and 9; review minor 10).
#pragma once

#include <cstdint>
#include <string>

namespace kr::game {

[[nodiscard]] inline std::string seatName(uint8_t seat, uint8_t localSeat)
{
    return seat == localSeat ? std::string("YOU") : "KART " + std::to_string(seat + 1);
}

} // namespace kr::game
