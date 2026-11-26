// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// MeshBuilder's primitives (Task 5): faces wound counter-clockwise seen from outside, unit normals, split() into
// 16-bit meshes, and the same bytes on every build.
#include "game/render/MeshBuilder.hpp"

#include "core/Vec3.hpp"
#include "game/render/MeshData.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <functional>
#include <string>
#include <vector>

using kr::core::Vec3;
using kr::game::kMaxMeshVertices;
using kr::game::MeshBuilder;
using kr::game::MeshData;
using kr::game::Rgba8;
using kr::game::transformPoint;
using kr::game::Xform;

namespace {

constexpr Rgba8 kSide{200, 40, 30, 255};
constexpr Rgba8 kTop{30, 200, 40, 255};

Vec3 corner(const MeshBuilder& b, size_t index)
{
    return b.vertices[b.indices[index]].position;
}

// A rotated, non-uniformly scaled and moved map, right-handed: a tilted frame whose axes are 2, 0.5 and 1.5 long.
Xform skewed()
{
    constexpr float yaw = 0.5f, tilt = 0.3f;
    const Vec3 x{std::cos(yaw), 0.0f, -std::sin(yaw)};
    const Vec3 forward{std::sin(yaw), 0.0f, std::cos(yaw)};
    const Vec3 up = Vec3{0.0f, 1.0f, 0.0f} * std::cos(tilt) + forward * std::sin(tilt);
    const Vec3 z = forward * std::cos(tilt) - Vec3{0.0f, 1.0f, 0.0f} * std::sin(tilt);
    return {x * 2.0f, up * 0.5f, z * 1.5f, {3.0f, -2.0f, 5.0f}};
}

// Every triangle of the convex mesh `b` has its geometric normal (from the winding) pointing away from `inside`, and,
// when `flat`, every one of its vertex normals equal to it.
bool facesOutward(const MeshBuilder& b, Vec3 inside, bool flat)
{
    for (size_t t = 0; t + 2 < b.indices.size(); t += 3) {
        const Vec3 a = corner(b, t), p = corner(b, t + 1), c = corner(b, t + 2);
        const Vec3 n = kr::core::normalized(cross(p - a, c - a));
        if (kr::core::lengthSq(n) == 0.0f || dot(n, (a + p + c) / 3.0f - inside) <= 0.0f) {
            return false;
        }
        for (size_t k = 0; flat && k < 3; ++k) {
            if (dot(b.vertices[b.indices[t + k]].normal, n) < 0.999f) {
                return false;
            }
        }
    }
    return !b.indices.empty();
}

bool unitNormals(const MeshBuilder& b)
{
    for (const auto& v : b.vertices) {
        if (std::fabs(kr::core::length(v.normal) - 1.0f) > 1.0e-3f) {
            return false;
        }
    }
    return !b.vertices.empty();
}

// Every primitive, under the skewed map.
void everything(MeshBuilder& b)
{
    const Xform m = skewed();
    b.box(m, kSide, kTop);
    b.wedge(m, kSide, kTop);
    b.bevelBox(m, {1.0f, 1.0f, 1.0f}, 0.2f, kSide, kTop);
    b.prism(m, 12, 1.0f, 0.5f, 1.0f, kSide, kTop, true, true);
    b.sphere(m, 10, 8, kSide);
}

} // namespace

TEST_SUITE("game/mesh-builder") {
TEST_CASE("tri and quad wind counter-clockwise seen from the outward side, whichever way round they are given")
{
    for (const Vec3 outward : {Vec3{0, 0, 1}, Vec3{0, 0, -1}}) {
        MeshBuilder b;
        b.quad({0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, kSide, outward);
        b.tri({0, 0, 3}, {0, 1, 3}, {1, 0, 3}, kSide, outward);
        for (size_t t = 0; t + 2 < b.indices.size(); t += 3) {
            const Vec3 n = cross(corner(b, t + 1) - corner(b, t), corner(b, t + 2) - corner(b, t));
            CHECK(dot(n, outward) > 0.0f);
            CHECK(dot(b.vertices[b.indices[t]].normal, outward) > 0.99f);
        }
        CHECK(b.indices.size() == 9); // a quad is two triangles
    }
}

TEST_CASE("a degenerate triangle adds nothing")
{
    MeshBuilder b;
    b.tri({0, 0, 0}, {1, 0, 0}, {2, 0, 0}, kSide, {0, 1, 0});
    CHECK(b.vertices.empty());
    CHECK(b.indices.empty());
}

TEST_CASE("every face of box, wedge, bevelBox and prism points outward, in unit space and under a skewed map")
{
    for (const Xform m : {Xform{}, skewed()}) {
        {
            MeshBuilder b;
            b.box(m, kSide, kTop);
            CHECK(b.indices.size() == 6 * 6);
            CHECK(facesOutward(b, transformPoint(m, {0, 0, 0}), true));
        }
        {
            MeshBuilder b;
            b.wedge(m, kSide, kTop);
            CHECK(facesOutward(b, transformPoint(m, {0, 1.0f / 3.0f, 1.0f / 3.0f}), true));
        }
        {
            MeshBuilder b;
            b.bevelBox(m, {1, 1, 1}, 0.2f, kSide, kTop);
            CHECK(facesOutward(b, transformPoint(m, {0, 0, 0}), true));
        }
        for (const float r1 : {1.0f, 0.5f, 0.0f}) {
            MeshBuilder b;
            b.prism(m, 12, 1.0f, r1, 1.0f, kSide, kTop, true, true);
            CHECK(facesOutward(b, transformPoint(m, {0, 0.25f, 0}), true));
        }
        {
            MeshBuilder b;
            b.sphere(m, 10, 8, kSide);
            CHECK(facesOutward(b, transformPoint(m, {0, 0, 0}), false));
        }
    }
}

TEST_CASE("a box without its bottom has no downward face; with it, the top takes the top colour")
{
    MeshBuilder with, without;
    with.box({}, kSide, kTop);
    without.box({}, kSide, kTop, true);
    CHECK(without.indices.size() == with.indices.size() - 6);
    for (const auto& v : without.vertices) {
        CHECK(v.normal.y > -0.5f);
    }
    for (const auto& v : with.vertices) {
        const Rgba8 want = v.normal.y > 0.5f ? kTop : kSide;
        CHECK(std::memcmp(&v.color, &want, sizeof(Rgba8)) == 0);
    }
}

TEST_CASE("every normal has unit length, under a skewed map too")
{
    MeshBuilder b;
    everything(b);
    CHECK(unitNormals(b));
    MeshBuilder unit;
    unit.sphere({}, 10, 8, kSide);
    CHECK(unitNormals(unit));
}

TEST_CASE("split keeps every triangle in order, and every part is below 65,536 vertices")
{
    // 17,500 separate quads: 70,000 vertices, more than one 16-bit mesh holds.
    MeshBuilder b;
    for (int i = 0; i < 17500; ++i) {
        const auto x = static_cast<float>(i);
        b.quad({x, 0, 0}, {x + 1, 0, 0}, {x + 1, 0, 1}, {x, 0, 1}, kSide, {0, 1, 0});
    }
    REQUIRE(b.vertices.size() == 70000);
    const std::vector<MeshData> parts = b.split();
    CHECK(parts.size() >= 2);
    size_t triangles = 0;
    for (const MeshData& part : parts) {
        CHECK(part.vertices.size() < 65536);
        CHECK(part.vertices.size() <= kMaxMeshVertices);
        CHECK(part.indices.size() % 3 == 0);
        for (size_t t = 0; t < part.indices.size(); t += 3, ++triangles) {
            for (size_t k = 0; k < 3; ++k) {
                REQUIRE(part.indices[t + k] < part.vertices.size());
                const Vec3 got = part.vertices[part.indices[t + k]].position;
                const Vec3 want = corner(b, 3 * triangles + k);
                REQUIRE(got == want);
            }
        }
    }
    CHECK(triangles == b.indices.size() / 3);
}

TEST_CASE("split shares the vertices of a smooth shape, and an empty builder gives no parts")
{
    MeshBuilder b;
    b.sphere({}, 10, 8, kSide);
    const std::vector<MeshData> parts = b.split();
    REQUIRE(parts.size() == 1);
    CHECK(parts[0].vertices.size() == b.vertices.size());
    CHECK(parts[0].indices.size() == b.indices.size());
    CHECK(MeshBuilder{}.split().empty());
}

TEST_CASE("building twice gives identical bytes")
{
    MeshBuilder a, b;
    everything(a);
    everything(b);
    REQUIRE(a.vertices.size() == b.vertices.size());
    REQUIRE(a.indices.size() == b.indices.size());
    CHECK(std::memcmp(a.vertices.data(), b.vertices.data(), a.vertices.size() * sizeof(kr::game::Vertex)) == 0);
    CHECK(std::memcmp(a.indices.data(), b.indices.data(), a.indices.size() * sizeof(uint32_t)) == 0);
    const std::vector<MeshData> pa = a.split(), pb = b.split();
    REQUIRE(pa.size() == pb.size());
    CHECK(std::memcmp(pa[0].vertices.data(), pb[0].vertices.data(), pa[0].vertices.size() * sizeof(kr::game::Vertex)) ==
          0);
}
} // TEST_SUITE("game/mesh-builder")
