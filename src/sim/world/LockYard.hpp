// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Lock Yard's layout constants (v1.2 Task 2, the arena report's P2-1). The arena itself is lockYard() (Arenas.hpp,
// built in LockYard.cpp). Drawn for this project: a drained canal lock yard, walled, with no lethal surface. Every
// part, spawn, loot point and prop comes in fours, turned by quarter turns about the centre; the north quarter is the
// one written out. Metres; x east, y up, z north.
#pragma once

namespace kr::sim::lock {

inline constexpr float kYardHalf = 42.0f; // the walls' inner faces: an 84 m square
inline constexpr float kFloorCell = 3.0f; // the ground's cells: every hole's edge falls on a cell edge
inline constexpr float kWallTop = 2.0f, kWallBottom = -3.0f, kWallThick = 1.0f; // down past the basins' floors

// The keeper's deck: a 24 m square, 3 m high, with a slope on every side and every corner, so it is a flat-topped mound
// with no wall, nook or step round it: each side 3 m over kSlopeRun (18.4 degrees), down to a 42 m square foot. The
// landmark stands in its middle: the gate tower, 2 m square and 9 m tall (narrower than the navmesh's margin, so its
// top is no island of the bots' graph).
inline constexpr float kDeckHalf = 12.0f, kDeckTop = 3.0f, kSlopeRun = 9.0f;
inline constexpr float kFootHalf = kDeckHalf + kSlopeRun;
inline constexpr float kTowerHalf = 1.0f, kTowerTop = 12.0f;

// The north basin: x -kBasinHalfLength to kBasinHalfLength (24 m), from the deck's foot to the north wall (21 m wide:
// room for a kart's U-turn from its middle at 8 m/s), its floor at kBasinFloor; a ramp at each end across its full
// width, kBasinRampRun long (17.4 degrees). The deck's north slope drops into it; beyond its ends, the yard's corners,
// 30 m square, each holding two basins' ends and a corner of the deck's foot.
inline constexpr float kBasinHalfLength = 12.0f, kBasinZ0 = kFootHalf, kBasinFloor = -2.5f, kBasinRampRun = 8.0f;

// A kerb on the deck's foot beside each basin ramp's top, kKerbLength along it: there the ramp is less than the
// navmesh's 0.4 m climb below the deck's foot, and the bots' graph would join the two across a step a kart cannot
// climb. On the deck's side, out of the basin's lane (in it, a kart leaving along the wall hit the kerb and tipped).
inline constexpr float kKerbLength = 3.0f, kKerbThick = 0.5f, kKerbTop = 0.8f;

// A 45 degree wall across each corner, kChamferLeg along each wall.
inline constexpr float kChamferLeg = 9.0f;

} // namespace kr::sim::lock
