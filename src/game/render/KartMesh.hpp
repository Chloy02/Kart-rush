// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A kart's look, sized from the same HandlingDef as its physics (D19), in its seat's colour. Until Task 5 implements
// it, one box the chassis' size.
#pragma once

#include "game/render/MeshData.hpp"
#include "sim/kart/HandlingDef.hpp"

#include <cstdint>

namespace kr::game {

// Kart space: origin at the sim's kart position, +Z forward, +Y up.
[[nodiscard]] MeshData buildKartMesh(const sim::HandlingDef& h, uint8_t seat);

} // namespace kr::game
