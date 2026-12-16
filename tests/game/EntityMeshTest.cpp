// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The entity looks (Task 10, D20): small meshes the renderer accepts, a mine that rests on its base, an octahedral
// crystal, and a Spike Ring hoop that clears the kart.
#include "game/render/EntityMesh.hpp"

#include "core/Vec3.hpp"
#include "game/render/MeshData.hpp"
#include "sim/world/EntityState.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <limits>

using namespace kr::game;
using kr::sim::EntityKind;

namespace {

// MeshData's rules (as Renderer::init checks them), unit normals, and the triangle budget.
void checkMesh(const MeshData& mesh)
{
    REQUIRE(!mesh.indices.empty());
    CHECK(mesh.indices.size() % 3 == 0);
    CHECK(mesh.indices.size() / 3 < 400);
    CHECK(mesh.vertices.size() <= kMaxMeshVertices);
    for (const uint16_t i : mesh.indices) {
        REQUIRE(i < mesh.vertices.size());
    }
    for (const Vertex& v : mesh.vertices) {
        REQUIRE(std::fabs(kr::core::length(v.normal) - 1.0f) <= 1.0e-3f);
    }
}

} // namespace

TEST_SUITE("game/entity-mesh") {

TEST_CASE("every entity kind, the crystal and the Spike Ring are small meshes the renderer accepts")
{
    for (int kind = 1; kind <= 6; ++kind) {
        CAPTURE(kind);
        checkMesh(buildEntityMesh(static_cast<EntityKind>(kind)));
    }
    checkMesh(buildLootMesh());
    checkMesh(buildSpikeRingMesh(1.5f));
}

TEST_CASE("None and unknown kinds have no mesh")
{
    CHECK(buildEntityMesh(EntityKind::None).vertices.empty());
    CHECK(buildEntityMesh(static_cast<EntityKind>(10)).indices.empty()); // M6: 7 is now the Shell
}

TEST_CASE("a mine rests on its base, at -radius")
{
    for (const EntityKind kind : {EntityKind::Mine, EntityKind::TestMine}) {
        const MeshData mesh = buildEntityMesh(kind);
        float lowest = std::numeric_limits<float>::infinity();
        for (const Vertex& v : mesh.vertices) {
            lowest = std::min(lowest, v.position.y);
        }
        CHECK(lowest == doctest::Approx(-kr::sim::kindDef(kind).radius).epsilon(1.0e-4));
    }
}

TEST_CASE("a rocket points along +Z")
{
    const MeshData mesh = buildEntityMesh(EntityKind::Rocket);
    float front = -1.0f, back = 1.0f;
    for (const Vertex& v : mesh.vertices) {
        front = std::max(front, v.position.z);
        back = std::min(back, v.position.z);
    }
    CHECK(front > -back); // the nose is further forward than the tail is back
}

TEST_CASE("the supply crystal is an octahedron, amber, with no mark")
{
    const MeshData mesh = buildLootMesh();
    CHECK(mesh.indices.size() == 8 * 3);
    for (const Vertex& v : mesh.vertices) {
        CHECK(v.color.r > v.color.g);
        CHECK(v.color.g > v.color.b);
    }
}

TEST_CASE("the Spike Ring's hoop clears the kart's footprint and stays level with its centre")
{
    const float radius = 1.5f;
    const MeshData mesh = buildSpikeRingMesh(radius);
    for (const Vertex& v : mesh.vertices) {
        const float r = std::hypot(v.position.x, v.position.z);
        REQUIRE(r >= 0.85f * radius);
        REQUIRE(r <= 1.5f * radius);
        REQUIRE(std::fabs(v.position.y) <= 0.3f);
    }
}

} // TEST_SUITE("game/entity-mesh")
