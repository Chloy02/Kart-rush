// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A mesh in our own types, as the builders make it and the renderer uploads it. raylib's Mesh stays inside
// Renderer.cpp (rule P6), so tests build and check meshes without raylib.
#pragma once

#include "core/Vec3.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace kr::game {

struct Rgba8 {
    uint8_t r = 0, g = 0, b = 0, a = 255;
};

struct Vertex {
    core::Vec3 position;
    core::Vec3 normal;
    Rgba8 color;
};
static_assert(sizeof(Vertex) == 28);

inline constexpr size_t kMaxMeshVertices = 65535; // 16-bit indices (ADR-001)

struct MeshData {
    std::vector<Vertex> vertices; // at most kMaxMeshVertices; front faces counter-clockwise seen from outside
    std::vector<uint16_t> indices;
};

} // namespace kr::game
