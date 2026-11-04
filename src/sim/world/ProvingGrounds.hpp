// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The proving grounds: spike S1's test arena, where M1's scenarios and gates drive.
#pragma once

#include "core/Vec3.hpp"
#include "sim/world/ArenaDef.hpp"

#include <array>

namespace kr::sim {

namespace proving {

// S1 arena.h's `layout`, verbatim. Metres; x east, y up, z north.
inline constexpr float kStripX0 = 0.0f, kStripX1 = 80.0f;
inline constexpr float kControlZ = 0.0f;                     // the coarse floor lane
inline constexpr float kSeamZ0 = 16.0f, kSeamZ1 = 24.0f;     // a strip of fine triangles (one MeshShape)
inline constexpr float kSliverZ0 = 36.0f, kSliverZ1 = 44.0f; // jittered sliver triangles (one MeshShape)
inline constexpr float kTileZ0 = 56.0f, kTileZ1 = 64.0f;     // separate 1 m box tiles (seams between bodies)
inline constexpr std::array<float, 3> kRampZ = {84.0f, 104.0f, 124.0f};
inline constexpr std::array<float, 3> kRampDeg = {15.0f, 25.0f, 35.0f};
inline constexpr float kRampX0 = 40.0f, kRampLen = 6.0f, kRampHalfW = 4.0f;
inline constexpr float kBridgeX0 = 20.0f, kBridgeX1 = 100.0f, kBridgeZ0 = -43.0f, kBridgeZ1 = -37.0f;
inline constexpr float kBridgeTop = 3.0f, kBridgeThick = 0.3f;
inline constexpr float kRailThick = 0.2f, kRailHeight = 1.0f;
inline constexpr float kLedgeX0 = 20.0f, kLedgeX1 = 60.0f, kLedgeZ0 = -120.0f, kLedgeZ1 = -80.0f, kLedgeTop = 1.0f;
inline constexpr float kWallX0 = -20.0f, kWallX1 = 140.0f, kWallFaceZ = -159.0f, kWallHeight = 3.0f; // a single box
inline constexpr float kSegWallFaceZ = -199.0f;  // a wall of abutting 2 m box segments
inline constexpr float kMeshWallFaceZ = -239.0f; // a wall made of a fine triangle mesh
inline constexpr float kOpenX = -120.0f;         // the open area's centre x: pile-ups, head-ons, drops
// The dense bumpy patch, over 4 mesh bodies.
inline constexpr float kDenseX0 = -64.0f, kDenseZ0 = 136.0f, kDenseSize = 4.0f, kDenseCell = 0.025f;
inline constexpr float kCornerX = 140.0f; // the end wall at the long wall's +x end: a concave inside corner

// Where S1's mixed scenario runs: the open area, and the bridge deck's centre.
inline constexpr core::Vec3 kOpenSiteCentre{-120.0f, 0.0f, 0.0f}, kDeckSiteCentre{60.0f, 0.0f, -40.0f};

} // namespace proving

// The proving grounds as data. Its spawn table is S1's open-site grid, which every version keeps: seat i at
// (kOpenX − 9 + 6·(i % 4), 0, −6 + 12·(i / 4)), facing yaw 0.8·i.
// PLACEHOLDER (M1 Task 1a): one 400 m floor box and the spawn table; Task 2 builds S1's whole arena.
[[nodiscard]] ArenaDef provingGrounds();

} // namespace kr::sim
