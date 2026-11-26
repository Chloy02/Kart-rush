// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The arena's look (Task 5) against its collision shapes (ADR-001): the drawn surface is the surface that is driven on.
// The cross-check casts the same rays at the meshes (brute force) and at the simulation's PhysicsWorld.
#include "game/render/ArenaMesh.hpp"

#include "core/FpEnv.hpp"
#include "core/Vec3.hpp"
#include "game/render/MeshData.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <limits>
#include <string>
#include <utility>
#include <variant>
#include <vector>

using kr::core::Vec3;
using kr::game::ArenaChunk;
using kr::game::ArenaVisual;
using kr::game::buildArenaVisual;
using kr::game::kMaxMeshVertices;
using kr::game::MeshData;
using namespace kr::sim;

namespace {

// The chunk's problems in Renderer::init's terms, or "".
std::string problem(const MeshData& mesh)
{
    if (mesh.vertices.empty() || mesh.indices.empty() || mesh.indices.size() % 3 != 0) {
        return "no triangles, or a partial one";
    }
    if (mesh.vertices.size() > kMaxMeshVertices) {
        return "too many vertices";
    }
    if (std::ranges::any_of(mesh.indices, [&mesh](uint16_t i) { return i >= mesh.vertices.size(); })) {
        return "an index is past the last vertex";
    }
    return {};
}

size_t triangleCount(const ArenaVisual& visual)
{
    size_t n = 0;
    for (const ArenaChunk& chunk : visual.chunks) {
        n += chunk.mesh.indices.size() / 3;
    }
    return n;
}

struct D3 {
    double x, y, z;
};
D3 sub(D3 a, D3 b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
D3 cross(D3 a, D3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
double dot(D3 a, D3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
D3 widen(Vec3 v)
{
    return {v.x, v.y, v.z};
}

// Möller-Trumbore, front faces only, as rlgl draws them (a face wound the wrong way is a face deleted): the distance
// along `dir` to the triangle, or infinity.
double rayTriangle(D3 origin, D3 dir, D3 a, D3 b, D3 c)
{
    const D3 e1 = sub(b, a), e2 = sub(c, a), p = cross(dir, e2);
    const double det = dot(e1, p); // positive when the triangle's counter-clockwise side faces the ray's origin
    if (det < 1.0e-14) {
        return std::numeric_limits<double>::infinity();
    }
    const D3 s = sub(origin, a);
    const double u = dot(s, p) / det;
    const D3 q = cross(s, e1);
    const double v = dot(dir, q) / det;
    constexpr double edge = 1.0e-9; // a ray down a shared edge must hit one of its triangles
    if (u < -edge || v < -edge || u + v > 1.0 + edge) {
        return std::numeric_limits<double>::infinity();
    }
    const double t = dot(e2, q) / det;
    return t > 0.0 ? t : std::numeric_limits<double>::infinity();
}

// How far along the unit `dir` the first drawn surface is from `origin`, infinity if none.
double drawnHit(const ArenaVisual& visual, Vec3 origin, Vec3 dir)
{
    double best = std::numeric_limits<double>::infinity();
    for (const ArenaChunk& chunk : visual.chunks) {
        const auto& v = chunk.mesh.vertices;
        const auto& idx = chunk.mesh.indices;
        for (size_t t = 0; t + 2 < idx.size(); t += 3) {
            best = std::min(best, rayTriangle(widen(origin), widen(dir), widen(v[idx[t]].position),
                                              widen(v[idx[t + 1]].position), widen(v[idx[t + 2]].position)));
        }
    }
    return best;
}

// Where the first drawn surface along the unit `dir` from `origin` is (infinite coordinates if there is none).
D3 drawnPoint(const ArenaVisual& visual, Vec3 origin, Vec3 dir)
{
    const double t = drawnHit(visual, origin, dir);
    const D3 o = widen(origin), d = widen(dir);
    return {o.x + t * d.x, o.y + t * d.y, o.z + t * d.z};
}

constexpr float kStart = 50.0f;

// The simulation's first hit of a 1 cm sphere sent along `displacement`.
Vec3 simHit(const PhysicsWorld& world, Vec3 from, Vec3 displacement)
{
    const kr::core::ScopedSimFpState fp;
    HitList hits;
    world.castSphere(0.01f, from, displacement, hits);
    REQUIRE(hits.count > 0);
    return hits.hits[0].point;
}

} // namespace

TEST_SUITE("game/arena-mesh") {
TEST_CASE("Proving Grounds: at most 100,000 triangles, and every chunk is one the renderer accepts")
{
    const ArenaVisual visual = buildArenaVisual(provingGrounds());
    CHECK(!visual.chunks.empty());
    CHECK(triangleCount(visual) <= 100000);
    CHECK(triangleCount(visual) > 1000);
    for (const ArenaChunk& chunk : visual.chunks) {
        CHECK(chunk.mesh.vertices.size() < 65536);
        CHECK(problem(chunk.mesh) == "");
    }
}

TEST_CASE("the bounds contain every part")
{
    const ArenaDef arena = provingGrounds();
    const ArenaVisual visual = buildArenaVisual(arena);
    constexpr float slack = 1.0e-3f;
    const auto contain = [&](Vec3 p) {
        CAPTURE(p.x);
        CAPTURE(p.y);
        CAPTURE(p.z);
        CHECK(p.x >= visual.boundsMin.x - slack);
        CHECK(p.y >= visual.boundsMin.y - slack);
        CHECK(p.z >= visual.boundsMin.z - slack);
        CHECK(p.x <= visual.boundsMax.x + slack);
        CHECK(p.y <= visual.boundsMax.y + slack);
        CHECK(p.z <= visual.boundsMax.z + slack);
    };
    for (const ArenaPart& part : arena.parts) {
        if (const auto* box = std::get_if<BoxPart>(&part)) {
            contain(box->center - box->halfExtents);
            contain(box->center + box->halfExtents);
        } else if (const auto* wedge = std::get_if<WedgePart>(&part)) {
            const float h = wedge->length * std::tan(wedge->angleDeg * 3.14159265f / 180.0f);
            contain(wedge->origin + Vec3{0, 0, -wedge->halfWidth});
            contain(wedge->origin + Vec3{wedge->length, h, wedge->halfWidth});
        } else {
            for (const Grid& g : std::get<MeshPart>(part).grids) {
                const Vec3 far = g.origin + g.du * static_cast<float>(g.nu) + g.dv * static_cast<float>(g.nv);
                contain(g.origin);
                contain(far);
            }
        }
    }
    // And no wider than the parts: the floor is 400 x 440 m.
    CHECK(visual.boundsMax.x - visual.boundsMin.x == doctest::Approx(400.0f).epsilon(0.01));
    CHECK(visual.boundsMax.z - visual.boundsMin.z == doctest::Approx(440.0f).epsilon(0.01));
}

TEST_CASE("the highest drawn surface is the simulation's, within 2 cm (3 cm on the dense patch)")
{
    using namespace proving;
    const ArenaVisual visual = buildArenaVisual(provingGrounds());
    const PhysicsWorld world(provingGrounds(), HandlingDef{});
    struct Sample {
        const char* what;
        float x, z, tolerance;
    };
    const float rampMidX = kRampX0 + 0.5f * kRampLen;
    const std::vector<Sample> samples = {
        {"floor", -150.3f, -250.7f, 0.02f},
        {"floor", -90.2f, 60.9f, 0.02f},
        {"floor", 170.6f, 110.4f, 0.02f},
        {"floor", -30.1f, -60.1f, 0.02f},
        {"floor beside the strips", 40.1f, 13.9f, 0.02f},
        {"seam strip", 40.13f, 20.07f, 0.02f},
        {"seam strip", 3.3f, 17.1f, 0.02f},
        {"sliver strip", 33.37f, 40.21f, 0.02f},
        {"sliver strip", 77.1f, 43.2f, 0.02f},
        {"tile top", 12.4f, 60.1f, 0.02f},
        {"tile top", 79.6f, 57.3f, 0.02f},
        {"ramp 15", rampMidX, kRampZ[0] + 1.0f, 0.02f},
        {"ramp 25", rampMidX, kRampZ[1] - 2.0f, 0.02f},
        {"ramp 35", rampMidX, kRampZ[2] + 0.3f, 0.02f},
        {"ramp 35, near the lip", kRampX0 + 5.7f, kRampZ[2], 0.02f},
        {"bridge deck", 60.2f, -40.1f, 0.02f},
        {"bridge deck", 22.5f, -38.3f, 0.02f},
        {"bridge rail", 60.0f, -42.9f, 0.02f},
        {"ledge top", 40.3f, -100.2f, 0.02f},
        {"long wall top", 50.4f, -159.5f, 0.02f},
        {"segmented wall top", 50.4f, -199.5f, 0.02f},
        {"dense patch", -61.987f, 138.017f, 0.03f},
        {"dense patch", -63.41f, 137.23f, 0.03f},
        {"dense patch, the quarters' corner", -62.0f, 138.0f, 0.03f},
        {"dense patch", -60.63f, 139.41f, 0.03f},
    };
    for (const Sample& s : samples) {
        CAPTURE(s.what);
        CAPTURE(s.x);
        CAPTURE(s.z);
        const double drawn = drawnPoint(visual, {s.x, kStart, s.z}, {0, -1, 0}).y;
        const double driven = simHit(world, {s.x, kStart, s.z}, {0, -60, 0}).y;
        CHECK(std::fabs(drawn - driven) <= s.tolerance);
    }
    // The drawn heights are also what the arena's numbers say, so the check is not two copies of one mistake.
    const auto drawnAt = [&](float x, float z) { return drawnPoint(visual, {x, kStart, z}, {0, -1, 0}).y; };
    CHECK(drawnAt(60.2f, -40.1f) == doctest::Approx(kBridgeTop).epsilon(1.0e-4));
    CHECK(drawnAt(40.3f, -100.2f) == doctest::Approx(kLedgeTop).epsilon(1.0e-4));
    CHECK(drawnAt(rampMidX, kRampZ[1] - 2.0f) ==
          doctest::Approx(0.5f * kRampLen * std::tan(kRampDeg[1] * 3.14159265f / 180.0f)).epsilon(1.0e-3));
}

TEST_CASE("the long wall's face and the end wall's face are the simulation's, within 2 cm")
{
    using namespace proving;
    const ArenaVisual visual = buildArenaVisual(provingGrounds());
    const PhysicsWorld world(provingGrounds(), HandlingDef{});
    {
        const Vec3 from{100.37f, 1.5f, -100.0f};
        const double drawn = drawnPoint(visual, from, {0, 0, -1}).z;
        CHECK(std::fabs(drawn - static_cast<double>(simHit(world, from, {0, 0, -100}).z)) <= 0.02);
        CHECK(drawn == doctest::Approx(kWallFaceZ).epsilon(1.0e-4));
    }
    {
        const Vec3 from{100.37f, 1.5f, -150.0f};
        const double drawn = drawnPoint(visual, from, {1, 0, 0}).x;
        CHECK(std::fabs(drawn - static_cast<double>(simHit(world, from, {100, 0, 0}).x)) <= 0.02);
        CHECK(drawn == doctest::Approx(kCornerX).epsilon(1.0e-4));
    }
    {
        // The mesh wall is one-sided in the simulation and drawn from both sides: a ray from behind meets it too.
        const Vec3 front{60.1f, 1.5f, -230.0f}, behind{60.1f, 1.5f, -250.0f};
        CHECK(drawnPoint(visual, front, {0, 0, -1}).z == doctest::Approx(kMeshWallFaceZ).epsilon(1.0e-4));
        CHECK(drawnPoint(visual, behind, {0, 0, 1}).z == doctest::Approx(kMeshWallFaceZ).epsilon(1.0e-4));
    }
}

TEST_CASE("only floor-level grids are left out of the shadow map")
{
    const ArenaVisual visual = buildArenaVisual(provingGrounds());
    bool someCast = false, someDoNot = false, tallCaster = false;
    for (const ArenaChunk& chunk : visual.chunks) {
        someCast = someCast || chunk.castsShadow;
        someDoNot = someDoNot || !chunk.castsShadow;
        for (const auto& v : chunk.mesh.vertices) {
            if (!chunk.castsShadow) {
                CHECK(v.position.y == doctest::Approx(0.0f).epsilon(1.0e-4));
            } else if (v.position.y > 3.9f) {
                tallCaster = true; // the bridge's rails
            }
        }
    }
    CHECK(someCast);
    CHECK(someDoNot);
    CHECK(tallCaster);
}

TEST_CASE("a grid leaves out the cells whose centres lie strictly inside a hole, and merges rows when it has none")
{
    const auto grid = [](std::vector<Rect> holes) {
        Grid g;
        g.origin = {0, 0, 0};
        g.du = {1, 0, 0};
        g.dv = {0, 0, 1};
        g.nu = 4;
        g.nv = 3;
        g.normal = {0, 1, 0};
        g.holes = std::move(holes);
        ArenaDef arena;
        arena.parts.emplace_back(MeshPart{{g}});
        return triangleCount(buildArenaVisual(arena));
    };
    CHECK(grid({}) == 6u);                          // a quad per row
    CHECK(grid({{1.4f, 1.4f, 1.6f, 1.6f}}) == 22u); // cell (1, 1) of 12 goes: the hole holds its centre (1.5, 1.5)
    CHECK(grid({{1.5f, 1.5f, 2.5f, 2.5f}}) == 24u); // centres on the hole's edge are not strictly inside
    CHECK(grid({{0.0f, 0.0f, 4.0f, 3.0f}}) == 0u);  // every centre inside: nothing left
}

TEST_CASE("a box and a wedge are drawn as their own shapes, a ramp of 35 degrees included")
{
    ArenaDef arena;
    arena.parts.emplace_back(BoxPart{{10, 1, 20}, {2, 1, 3}});         // a block on the floor
    arena.parts.emplace_back(WedgePart{{0, 0, 0}, 6.0f, 4.0f, 35.0f}); // S1's ramp
    const ArenaVisual visual = buildArenaVisual(arena);
    REQUIRE(!visual.chunks.empty());
    CHECK(visual.boundsMin.x == doctest::Approx(0.0f));
    CHECK(visual.boundsMax.x == doctest::Approx(12.0f));
    CHECK(visual.boundsMin.z == doctest::Approx(-4.0f));
    CHECK(visual.boundsMax.z == doctest::Approx(23.0f));
    CHECK(visual.boundsMax.y == doctest::Approx(6.0f * std::tan(35.0f * 3.14159265f / 180.0f)).epsilon(1.0e-3));
    CHECK(drawnPoint(visual, {3.0f, kStart, 1.0f}, {0, -1, 0}).y ==
          doctest::Approx(3.0f * std::tan(35.0f * 3.14159265f / 180.0f)).epsilon(1.0e-3));
}

TEST_CASE("an arena with no parts gives no chunks")
{
    CHECK(buildArenaVisual(ArenaDef{}).chunks.empty());
}

TEST_CASE("building twice gives identical meshes")
{
    const ArenaVisual a = buildArenaVisual(provingGrounds()), b = buildArenaVisual(provingGrounds());
    REQUIRE(a.chunks.size() == b.chunks.size());
    for (size_t c = 0; c < a.chunks.size(); ++c) {
        CHECK(a.chunks[c].castsShadow == b.chunks[c].castsShadow);
        CHECK(a.chunks[c].mesh.indices == b.chunks[c].mesh.indices);
        REQUIRE(a.chunks[c].mesh.vertices.size() == b.chunks[c].mesh.vertices.size());
        CHECK(std::memcmp(a.chunks[c].mesh.vertices.data(), b.chunks[c].mesh.vertices.data(),
                          a.chunks[c].mesh.vertices.size() * sizeof(kr::game::Vertex)) == 0);
    }
}
} // TEST_SUITE("game/arena-mesh")
