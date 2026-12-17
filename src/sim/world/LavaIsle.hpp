// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Lava Isle's layout constants (M6 D8). The arena itself is lavaIsle() (Arenas.hpp, built in LavaIsle.cpp). Drawn for
// this project: a square island in a lava sea, a lava pit in the middle, a raised plateau in each corner. Every part,
// spawn, loot point and prop comes in fours, turned by quarter turns about the centre. Metres; x east, y up, z north.
#pragma once

namespace kr::sim::lava {

inline constexpr float kIslandHalf = 48.0f; // the floor: a 96 m square at y 0
inline constexpr float kFloorCell = 3.0f;   // the floor's cells: the pit's edges fall on cell edges
inline constexpr float kRimInner = 47.0f;   // the rim wall's inner face; the wall runs to the island's edge
inline constexpr float kRimTop = 1.2f, kRimBottom = -2.0f; // the rim wall reaches below the lava, as the cliff

inline constexpr float kPitHalf = 9.0f; // the pit: an 18 m square hole in the floor
inline constexpr float kPitFloor = -4.0f;
inline constexpr float kLavaTop = -1.5f; // the pit's lava and the sea's
// v1.1 P1-6: a solid basalt spire, a 4 m square from the pit's floor to +8 m, the landmark that blocks the line across
// the pit. It stands in the lava, out of a kart's reach.
inline constexpr float kSpireHalf = 2.0f, kSpireTop = 8.0f;

// The four corner plateaus: |x| and |z| from kPlateauNear to kPlateauFar, kPlateauTop high. The north-east one is
// climbed by two ramps that meet at its inner corner: one on its west face, rising east, and one on its south face,
// rising north. Each rises kPlateauTop over kRampRun (14.9 degrees) and is kRampWidth wide.
inline constexpr float kPlateauNear = 25.0f, kPlateauFar = 39.0f, kPlateauTop = 3.0f;
inline constexpr float kRampRun = 11.25f, kRampWidth = 9.0f; // FX4: 9 m wide (was 6)
inline constexpr float kParapetTop = 4.2f; // a 1 m parapet along each plateau's two outer edges, 1.2 m high

inline constexpr float kSeaHalf = 120.0f, kSeaBottom = -40.0f; // the lava sea's safety boxes, outside the island

} // namespace kr::sim::lava
