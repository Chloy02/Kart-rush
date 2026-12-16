// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The props' meshes (M6 D9): one low-poly, vertex-coloured mesh per PropKind, drawn by the renderer's instanced path,
// once per pass for every prop of its kind. Our own shapes, made of MeshBuilder's primitives. No raylib (rule P6).
#pragma once

#include "game/render/MeshData.hpp"
#include "sim/world/ArenaDef.hpp"

#include <cstddef>

namespace kr::game {

inline constexpr size_t kMaxPropTriangles = 600; // per kind, so that 400 props stay cheap (D9)

// The prop at scale 1 and yaw 0, in its own space: its ground point is the origin, its lowest point is at y = 0, and
// it faces +Z. Empty for a value no kind has.
[[nodiscard]] MeshData buildPropMesh(sim::PropKind kind);

} // namespace kr::game
