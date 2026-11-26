// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Low-poly geometry in our own types, ported from spike R1's Geometry.cpp. Flat faces get their own vertices (a faceted
// look); a sphere shares them. Every primitive is told which way is outward, and tri() and quad() wind each face
// counter-clockwise seen from outside, because rlgl culls back faces and a wrong winding silently deletes a face.
// Indices are 32-bit here; split() cuts a builder into MeshData's 16-bit pieces (ADR-001: below 65,536 vertices).
#pragma once

#include "core/Vec3.hpp"
#include "game/render/MeshData.hpp"

#include <cstdint>
#include <vector>

namespace kr::game {

// An affine map from a primitive's unit space: p becomes t + x * p.x + y * p.y + z * p.z, so x, y and z are the images
// of the unit axes, and their lengths are the scale. Keep them right-handed (x cross y is z in direction): a mirror
// map turns a sphere's normals inside out.
struct Xform {
    core::Vec3 x{1.0f, 0.0f, 0.0f}, y{0.0f, 1.0f, 0.0f}, z{0.0f, 0.0f, 1.0f}, t;
};

[[nodiscard]] core::Vec3 transformPoint(const Xform& m, core::Vec3 p);

// The unit cube [-1, 1]^3 onto the axis-aligned box around `center`.
[[nodiscard]] inline Xform boxXform(core::Vec3 center, core::Vec3 half)
{
    return {{half.x, 0.0f, 0.0f}, {0.0f, half.y, 0.0f}, {0.0f, 0.0f, half.z}, center};
}

struct MeshBuilder {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;

    // A planar convex polygon of 3 or 4 corners, in any order round. A degenerate one adds nothing.
    void tri(core::Vec3 a, core::Vec3 b, core::Vec3 c, Rgba8 color, core::Vec3 outward);
    void quad(core::Vec3 a, core::Vec3 b, core::Vec3 c, core::Vec3 d, Rgba8 color, core::Vec3 outward);

    // The unit cube [-1, 1]^3 under `m`; `top` colours its +Y face.
    void box(const Xform& m, Rgba8 side, Rgba8 top, bool skipBottom = false);
    // A box of half extents `half` (in unit space, before `m`) with its edges and corners chamfered by `bevel`.
    void bevelBox(const Xform& m, core::Vec3 half, float bevel, Rgba8 side, Rgba8 top);
    // A ramp: footprint [-1, 1] in x and z, height 0 at z = -1 rising to 1 at z = +1, a vertical face at z = +1.
    void wedge(const Xform& m, Rgba8 side, Rgba8 top);
    // A frustum along +Y from y = 0 (radius r0) to y = h (radius r1; 0 makes a cone), with optional end caps. A
    // cylinder is r0 = r1. The first rim vertex lies on +X.
    void prism(const Xform& m, int segments, float r0, float r1, float h, Rgba8 side, Rgba8 cap, bool capBottom,
               bool capTop);
    // A smooth unit sphere under `m`.
    void sphere(const Xform& m, int segments, int rings, Rgba8 color);

    // The triangles in order, in as many meshes as it takes to keep each at 65,535 vertices or fewer, none cut.
    [[nodiscard]] std::vector<MeshData> split() const;
};

} // namespace kr::game
