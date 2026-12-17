// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Sky Docks (M6 D8), drawn for this project: a railed 30 m hub and four open docks at y 0, joined by railed bridges,
// over a void. Its layout constants, as ProvingGrounds.hpp has; skyDocks() (Arenas.hpp) builds the arena from them.
#pragma once

#include "core/Vec3.hpp"

#include <array>
#include <cstdint>

namespace kr::sim {

namespace sky {

// Metres; x east, y up, z north. Every deck's top is at y 0. The layout is given in the north dock's frame (x across
// the dock, z out along its axis), and each dock is the north one turned about the origin (onDock).
inline constexpr float kHubHalf = 15.0f;                    // the hub: a 30 m square, centred on the origin
inline constexpr float kDockNear = 25.0f, kDockFar = 49.0f; // a dock's ends along its axis: 24 m long
inline constexpr float kDockHalfWidth = 10.0f;              // 20 m across
inline constexpr float kBridgeHalfWidth = 5.0f;             // 10 m wide (FX4: 6 m before), hub to dock
inline constexpr float kDeckThick = 1.0f;
inline constexpr float kRailHeight = 0.8f, kRailThick = 0.25f; // the bridges' rails, the hub's and docks' beside them
// v1.1 (P1-1): a railed L-shaped wharf, 12 m wide, joins the far halves of the north and east docks: x 10..37 by z
// 37..49 off the north dock's east side, then x 37..49 by z 10..49 into the east dock's north side. Its twin, turned a
// half turn, joins the south and west docks: a figure-eight with the hub at its waist.
inline constexpr float kWharfWidth = 12.0f, kWharfInner = kDockFar - kWharfWidth;
inline constexpr float kMoundHalf = 6.0f, kMoundHeight = 1.0f; // the hub's mound (P1-3): 12 x 12 m, 1 m high
// The void: a hazard box under everything, so a kart that leaves a deck is wrecked about 1.6 s later, inside M3's
// 3 s credit window (D8).
inline constexpr float kVoidTop = -12.0f, kVoidBottom = -200.0f, kVoidHalf = 150.0f;

// The docks by quarter turn, clockwise seen from above: north, east, south, west.
enum class Dock : uint8_t { North, East, South, West };
inline constexpr std::array<Dock, 4> kDocks{Dock::North, Dock::East, Dock::South, Dock::West};

// The point (x, y, z) of the north dock's frame on dock d: the north dock turned by d quarter turns about the origin.
// Exact in floating point (swaps and negations only). A yaw turns with it by d × pi/2.
[[nodiscard]] constexpr core::Vec3 onDock(Dock d, core::Vec3 p)
{
    switch (d) {
    case Dock::North:
        break;
    case Dock::East:
        return {p.z, p.y, -p.x};
    case Dock::South:
        return {-p.x, p.y, -p.z};
    case Dock::West:
        return {-p.z, p.y, p.x};
    }
    return p;
}

} // namespace sky

} // namespace kr::sim
