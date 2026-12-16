// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A kart's look, sized from the same HandlingDef as its physics (D19), in its seat's colour: a bevelled body with a
// nose, four wheels resting at the hardpoints, a seat and a helmeted driver. One mesh, a few hundred triangles.
#pragma once

#include "game/render/MeshData.hpp"
#include "game/save/Cosmetics.hpp"
#include "sim/kart/HandlingDef.hpp"

#include <cstdint>

namespace kr::game {

// Kart space: origin at the sim's kart position (the chassis capsule's centre), +Z forward, +Y up, so the wheels'
// lowest points are at y = -rideHeight(h). `seat` wraps past the 8 seat colours.
[[nodiscard]] MeshData buildKartMesh(const sim::HandlingDef& h, uint8_t seat);
// The same kart wearing `look` (M6 D23): the paint on the body, the seat's colour kept on the stripe and the helmet,
// and the topper and wheels. KartLook{} gives the 2-argument form's mesh byte for byte (D7).
[[nodiscard]] MeshData buildKartMesh(const sim::HandlingDef& h, uint8_t seat, const KartLook& look);

} // namespace kr::game
