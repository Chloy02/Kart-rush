// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The props' meshes (M6 D9): one per PropKind, each a mesh the renderer accepts, small enough to draw 400 of, standing
// on its ground point, with every face wound outward (rlgl culls back faces, so a face wound inward is a face deleted).
#include "game/render/PropMesh.hpp"

#include "core/Vec3.hpp"
#include "game/render/MeshData.hpp"
#include "sim/world/ArenaDef.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <limits>

using kr::core::Vec3;
using kr::game::buildPropMesh;
using kr::game::MeshData;
using kr::sim::PropKind;

namespace {

constexpr int kKinds = static_cast<int>(PropKind::Count);

PropKind kindOf(int i)
{
    return static_cast<PropKind>(i);
}

} // namespace

TEST_SUITE("game/prop-mesh") {

TEST_CASE("every kind is a mesh the renderer accepts, of at most 600 triangles")
{
    for (int i = 0; i < kKinds; ++i) {
        CAPTURE(i);
        const MeshData mesh = buildPropMesh(kindOf(i));
        REQUIRE(!mesh.vertices.empty());
        REQUIRE(!mesh.indices.empty());
        CHECK(mesh.indices.size() % 3 == 0);
        CHECK(mesh.vertices.size() <= kr::game::kMaxMeshVertices);
        CHECK(mesh.indices.size() / 3 <= kr::game::kMaxPropTriangles);
        CHECK(std::ranges::all_of(mesh.indices, [&mesh](uint16_t v) { return v < mesh.vertices.size(); }));
    }
    CHECK(kr::game::kMaxPropTriangles == 600u);
}

TEST_CASE("every kind stands on its ground point: its lowest vertex at y 0, its footprint around the origin")
{
    for (int i = 0; i < kKinds; ++i) {
        CAPTURE(i);
        const MeshData mesh = buildPropMesh(kindOf(i));
        float lowest = std::numeric_limits<float>::infinity(), highest = -lowest, reach = 0.0f;
        for (const auto& v : mesh.vertices) {
            lowest = std::min(lowest, v.position.y);
            highest = std::max(highest, v.position.y);
            reach = std::max(reach, std::hypot(v.position.x, v.position.z));
        }
        CHECK(lowest == doctest::Approx(0.0f).epsilon(1.0e-5));
        CHECK(highest >= 0.4f); // something to see
        CHECK(highest <= 6.0f);
        CHECK(reach <= 2.5f);
    }
}

TEST_CASE("each kind fits where Sky Docks places it at scale 1: pillars, lamps, crates and barrels within 1 m")
{
    const auto width = [](PropKind kind) {
        float x = 0.0f, z = 0.0f;
        for (const auto& v : buildPropMesh(kind).vertices) {
            x = std::max(x, std::fabs(v.position.x));
            z = std::max(z, std::fabs(v.position.z));
        }
        return 2.0f * std::max(x, z);
    };
    for (const PropKind kind : {PropKind::Pillar, PropKind::Lamp, PropKind::Crate, PropKind::Barrel}) {
        CAPTURE(static_cast<int>(kind));
        CHECK(width(kind) <= 1.0f + 1.0e-5f); // on a plinth, or on half of a 2 x 3 m cargo block
    }
    CHECK(width(PropKind::Rock) >= 1.6f); // about 2 m across
    CHECK(width(PropKind::Rock) <= 2.6f);
}

TEST_CASE("every face is wound counter-clockwise seen from outside: its winding agrees with its normals")
{
    for (int i = 0; i < kKinds; ++i) {
        CAPTURE(i);
        const MeshData mesh = buildPropMesh(kindOf(i));
        for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
            const auto& a = mesh.vertices[mesh.indices[t]];
            const auto& b = mesh.vertices[mesh.indices[t + 1]];
            const auto& c = mesh.vertices[mesh.indices[t + 2]];
            const Vec3 face = kr::core::cross(b.position - a.position, c.position - a.position);
            CAPTURE(t);
            REQUIRE(kr::core::dot(face, a.normal + b.normal + c.normal) > 0.0f);
        }
    }
}

} // TEST_SUITE("game/prop-mesh")
