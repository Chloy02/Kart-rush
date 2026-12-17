// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The arena's look (Task 5) against its collision shapes (ADR-001): the drawn surface is the surface that is driven on.
// The cross-check casts the same rays at the meshes (brute force) and at the simulation's PhysicsWorld. M6 (Task 6)
// adds the props' batches, the hazard visuals and the looks, and pins Proving Grounds' chunks as they were before (D7).
#include "game/render/ArenaMesh.hpp"

#include "core/FpEnv.hpp"
#include "core/Hash.hpp"
#include "core/Vec3.hpp"
#include "game/render/MeshData.hpp"
#include "game/render/Palette.hpp"
#include "game/render/PropMesh.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/Arenas.hpp"
#include "sim/world/LavaIsle.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"
#include "sim/world/SkyDocks.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

using kr::core::Vec3;
using kr::game::ArenaChunk;
using kr::game::ArenaVisual;
using kr::game::buildArenaVisual;
using kr::game::kMaxMeshVertices;
using kr::game::MeshData;
using kr::game::PropBatch;
using kr::game::Rgba8;
using kr::game::SceneLook;
using namespace kr::sim;
namespace pal = kr::game::pal;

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

// Every chunk's flag, vertices and indices, in order. Vertex has no padding (MeshData.hpp's static_assert).
uint64_t chunksDigest(const ArenaVisual& visual)
{
    uint64_t h = kr::core::kFnvOffset;
    for (const ArenaChunk& chunk : visual.chunks) {
        const auto flag = static_cast<uint8_t>(chunk.castsShadow ? 1 : 0);
        h = kr::core::fnv1a64(std::as_bytes(std::span{&flag, 1}), h);
        h = kr::core::fnv1a64(std::as_bytes(std::span{chunk.mesh.vertices}), h);
        h = kr::core::fnv1a64(std::as_bytes(std::span{chunk.mesh.indices}), h);
    }
    return h;
}

void checkLook(const SceneLook& a, const SceneLook& b)
{
    CHECK(a.sunDir == b.sunDir);
    CHECK(a.sunColor == b.sunColor);
    CHECK(a.skyLight == b.skyLight);
    const auto bytes = [](kr::game::Rgba8 c) { return std::array<uint8_t, 4>{c.r, c.g, c.b, c.a}; };
    CHECK(bytes(a.fog) == bytes(b.fog));
    CHECK(bytes(a.skyTop) == bytes(b.skyTop));
    CHECK(a.fogNear == b.fogNear);
    CHECK(a.fogFar == b.fogFar);
}

// How steeply the sun comes down: 1 straight down, 0 along the horizon.
float sunHeight(const SceneLook& look)
{
    return -look.sunDir[1] / std::hypot(look.sunDir[0], look.sunDir[1], look.sunDir[2]);
}

std::vector<kr::game::Vertex> allVertices(const ArenaVisual& visual)
{
    std::vector<kr::game::Vertex> out;
    for (const ArenaChunk& chunk : visual.chunks) {
        out.insert(out.end(), chunk.mesh.vertices.begin(), chunk.mesh.vertices.end());
    }
    return out;
}

// The colour of the first drawn triangle along the unit `dir` from `origin` (its first corner's), if there is one.
std::optional<Rgba8> drawnColor(const ArenaVisual& visual, Vec3 origin, Vec3 dir)
{
    double best = std::numeric_limits<double>::infinity();
    std::optional<Rgba8> color;
    for (const ArenaChunk& chunk : visual.chunks) {
        const auto& v = chunk.mesh.vertices;
        const auto& idx = chunk.mesh.indices;
        for (size_t t = 0; t + 2 < idx.size(); t += 3) {
            const double d = rayTriangle(widen(origin), widen(dir), widen(v[idx[t]].position),
                                         widen(v[idx[t + 1]].position), widen(v[idx[t + 2]].position));
            if (d < best) {
                best = d;
                color = v[idx[t]].color;
            }
        }
    }
    return color;
}

bool same(Rgba8 a, Rgba8 b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

// One of the reserved hazard colours (v1.1 P0-1).
bool isHazard(Rgba8 c)
{
    return same(c, pal::kHazardHot) || same(c, pal::kHazardGlow) || same(c, pal::kHazardDark);
}
bool isHazard(std::optional<Rgba8> c)
{
    return c.has_value() && isHazard(*c);
}

// Red, orange or yellow: a colour saturated enough to read as one (at least 30%), with a hue from 0 to 70 degrees or
// from 330 up. Greys, browns as dull as basalt, and pastels are not.
bool warm(Rgba8 c)
{
    const int hi = std::max({c.r, c.g, c.b}), lo = std::min({c.r, c.g, c.b});
    if (hi == 0 || static_cast<double>(hi - lo) < 0.3 * hi) {
        return false;
    }
    const double d = hi - lo;
    double hue = hi == c.r   ? 60.0 * std::fmod((c.g - c.b) / d + 6.0, 6.0)
                 : hi == c.g ? 60.0 * ((c.b - c.r) / d + 2.0)
                             : 60.0 * ((c.r - c.g) / d + 4.0);
    return hue < 70.0 || hue >= 330.0;
}

float area(const MeshData& mesh)
{
    float sum = 0.0f;
    for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const Vec3 a = mesh.vertices[mesh.indices[t]].position;
        const Vec3 b = mesh.vertices[mesh.indices[t + 1]].position;
        const Vec3 c = mesh.vertices[mesh.indices[t + 2]].position;
        sum += 0.5f * kr::core::length(kr::core::cross(b - a, c - a));
    }
    return sum;
}

// Every arena but Proving Grounds, which keeps its look (D7): the M6 arenas and any added since.
std::vector<ArenaDef> paintedArenas()
{
    std::vector<ArenaDef> out;
    for (int id = 1; id < kArenaCount; ++id) {
        out.push_back(arenaDef(static_cast<ArenaId>(id)));
    }
    return out;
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
TEST_CASE("Proving Grounds is drawn byte for byte as before M6, with no props, under today's light (D7)")
{
    const ArenaVisual visual = buildArenaVisual(provingGrounds());
    // Pinned from the M5-era builder, before M6 touched it.
    CHECK(chunksDigest(visual) == 0xf8f29983e55d4621ULL);
    CHECK(visual.props.empty());
    // The renderer's constants before M6.
    SceneLook today;
    today.sunDir = {0.55f, -1.0f, 0.35f};
    today.sunColor = {0.80f, 0.76f, 0.68f};
    today.skyLight = {0.56f, 0.62f, 0.76f};
    today.fog = {178, 217, 250, 255};
    today.skyTop = {98, 166, 246, 255};
    today.fogNear = 55.0f;
    today.fogFar = 210.0f;
    checkLook(visual.look, today);
    checkLook(kr::game::sceneLookFor("proving-grounds"), today);
    checkLook(kr::game::sceneLookFor("no-such-arena"), today);
}

TEST_CASE("Lava Isle has a low warm sun and a short fog, Sky Docks a high white sun and a long haze (D10)")
{
    const SceneLook pg{}, lava = kr::game::sceneLookFor("lava-isle"), sky = kr::game::sceneLookFor("sky-docks");
    CHECK(buildArenaVisual(lavaIsle()).look.fogFar == lava.fogFar);
    CHECK(buildArenaVisual(skyDocks()).look.fogFar == sky.fogFar);

    CHECK(sunHeight(lava) < sunHeight(pg) - 0.2f);
    CHECK(lava.sunColor[0] > lava.sunColor[2] + 0.2f); // warm
    CHECK(lava.fog.r > lava.fog.b);                    // a dusky orange sky
    CHECK(lava.skyTop.r > lava.skyTop.g);
    CHECK(lava.fogFar < pg.fogFar);

    CHECK(sunHeight(sky) > sunHeight(pg) + 0.05f);
    CHECK(std::fabs(sky.sunColor[0] - sky.sunColor[2]) < 0.05f); // white
    CHECK(sky.fog.b >= sky.fog.r);                               // pale
    CHECK(sky.fogFar > pg.fogFar);

    for (const SceneLook* look : {&lava, &sky}) {
        CHECK(look->fogNear > 0.0f);
        CHECK(look->fogNear < look->fogFar);
        CHECK(look->fogFar < 400.0f); // inside the far clip plane, so the fog hides it
        CHECK(sunHeight(*look) > 0.3f);
    }
}

TEST_CASE("v1.1 P0-1, P0-2: each arena paints with a palette of its own; Proving Grounds keeps today's, and Lava "
          "Isle's floor is dark basalt, not the green checker")
{
    const auto paintBytes = [](std::string_view name) {
        const kr::game::ArenaPalette p = kr::game::sceneLookFor(name).paint;
        std::array<uint8_t, sizeof(p)> bytes{};
        std::memcpy(bytes.data(), &p, sizeof(p));
        return bytes;
    };
    const std::vector<ArenaDef> painted = paintedArenas(); // the names below view these (v1.2: a 4th outgrew SSO luck)
    std::vector<std::string_view> names{"proving-grounds"};
    for (const ArenaDef& arena : painted) {
        names.push_back(arena.name);
    }
    for (size_t i = 0; i < names.size(); ++i) {
        for (size_t j = i + 1; j < names.size(); ++j) {
            CAPTURE(names[i]);
            CAPTURE(names[j]);
            CHECK(paintBytes(names[i]) != paintBytes(names[j]));
        }
    }
    CHECK(paintBytes("no-such-arena") == paintBytes("proving-grounds"));

    const ArenaVisual isle = buildArenaVisual(lavaIsle());
    for (const auto& [x, z] : {std::pair{20.5f, 4.5f}, std::pair{-4.5f, -20.5f}, std::pair{1.5f, 43.5f}}) {
        CAPTURE(x);
        CAPTURE(z);
        const std::optional<Rgba8> floor = drawnColor(isle, {x, kStart, z}, {0, -1, 0});
        REQUIRE(floor.has_value());
        CHECK(std::max({floor->r, floor->g, floor->b}) <= 100); // dark
        CHECK(!same(*floor, pal::kFloorA));
        CHECK(!same(*floor, pal::kFloorB));
        CHECK(floor->g <= floor->r + 4); // not green
    }
}

TEST_CASE("v1.1 P0-1: the hazard stripe is kept for lethal surfaces: lava's top and the band along every edge that "
          "drops into lava or the void; nothing else wears it, and Proving Grounds has none")
{
    for (const auto& v : allVertices(buildArenaVisual(provingGrounds()))) {
        CHECK(!isHazard(v.color));
    }
    for (const ArenaDef& arena : paintedArenas()) {
        CAPTURE(arena.name);
        const ArenaVisual visual = buildArenaVisual(arena);
        // A probe beside a band finds a drop: nothing below, or a surface at least 1 m lower (the pit's lava).
        const auto dropAt = [&visual](float x, float y, float z) {
            const double hit = drawnHit(visual, {x, y + 20.0f, z}, {0, -1, 0});
            return std::isinf(hit) || 20.0 - hit < -1.0;
        };
        size_t lavaTriangles = 0, bandTriangles = 0;
        for (const ArenaChunk& chunk : visual.chunks) {
            const auto& v = chunk.mesh.vertices;
            const auto& idx = chunk.mesh.indices;
            for (size_t t = 0; t + 2 < idx.size(); t += 3) {
                const auto& a = v[idx[t]];
                const auto& b = v[idx[t + 1]];
                const auto& c = v[idx[t + 2]];
                const int hazard =
                    (isHazard(a.color) ? 1 : 0) + (isHazard(b.color) ? 1 : 0) + (isHazard(c.color) ? 1 : 0);
                if (hazard == 0) {
                    continue;
                }
                REQUIRE(hazard == 3); // a face is all hazard or none
                const Vec3 mid = (a.position + b.position + c.position) * (1.0f / 3.0f);
                CAPTURE(mid.x);
                CAPTURE(mid.y);
                CAPTURE(mid.z);
                const bool onLava = std::ranges::any_of(arena.features.hazards, [&mid](const HazardBox& h) {
                    return h.kind == HazardKind::Lava && std::fabs(mid.y - h.max.y) < 1.0e-4f && mid.x >= h.min.x &&
                           mid.x <= h.max.x && mid.z >= h.min.z && mid.z <= h.max.z;
                });
                if (onLava) {
                    ++lavaTriangles;
                    continue;
                }
                ++bandTriangles;
                CHECK((dropAt(mid.x + 1.3f, mid.y, mid.z) || dropAt(mid.x - 1.3f, mid.y, mid.z) ||
                       dropAt(mid.x, mid.y, mid.z + 1.3f) || dropAt(mid.x, mid.y, mid.z - 1.3f)));
            }
        }
        const bool lava =
            std::ranges::any_of(arena.features.hazards, [](const HazardBox& h) { return h.kind == HazardKind::Lava; });
        CHECK((lavaTriangles > 0) == lava);
        CHECK((bandTriangles > 0) == !arena.features.hazards.empty());
    }

    // And where the edges kill, the band is there: round the pit, and along the docks' open ends and sides.
    const ArenaVisual isle = buildArenaVisual(lavaIsle());
    const auto isleAt = [&isle](float x, float z) { return drawnColor(isle, {x, kStart, z}, {0, -1, 0}); };
    CHECK(isHazard(isleAt(0.3f, lava::kPitHalf + 0.6f)));
    CHECK(isHazard(isleAt(-0.3f, -lava::kPitHalf - 0.6f)));
    CHECK(isHazard(isleAt(lava::kPitHalf + 0.6f, 4.3f)));
    CHECK(isHazard(isleAt(-lava::kPitHalf - 0.6f, -4.3f)));
    CHECK(isHazard(isleAt(2.3f, 2.3f)));                    // the lava itself
    CHECK(!isHazard(isleAt(0.3f, lava::kPitHalf + 3.0f)));  // the floor past the band
    CHECK(!isHazard(isleAt(0.3f, lava::kRimInner - 0.6f))); // the rim wall holds you in
    const ArenaVisual docks = buildArenaVisual(skyDocks());
    const auto docksAt = [&docks](float x, float z) { return drawnColor(docks, {x, kStart, z}, {0, -1, 0}); };
    CHECK(isHazard(docksAt(6.3f, sky::kDockFar - 0.6f)));           // the north dock's far end
    CHECK(isHazard(docksAt(-(sky::kDockHalfWidth - 0.6f), 37.3f))); // its west side (v1.1: the east side is railed)
    CHECK(isHazard(
        docksAt(-37.3f, sky::kDockHalfWidth - 0.6f)));     // the west dock's north side (v1.1: the south is railed)
    CHECK(!isHazard(docksAt(8.3f, sky::kHubHalf - 0.6f))); // the hub's railed edge
    CHECK(!isHazard(docksAt(0.3f, 0.5f * (sky::kHubHalf + sky::kDockNear)))); // the bridge's middle
}

TEST_CASE("v1.1 P0-1: rails and ramps are painted with no red, orange or yellow outside Proving Grounds")
{
    size_t rails = 0, ramps = 0;
    for (const ArenaDef& arena : paintedArenas()) {
        CAPTURE(arena.name);
        for (const ArenaPart& part : arena.parts) {
            bool check = std::holds_alternative<WedgePart>(part);
            ramps += check ? 1 : 0;
            if (const auto* box = std::get_if<BoxPart>(&part)) {
                check = std::min({box->halfExtents.x, box->halfExtents.y, box->halfExtents.z}) < 0.15f;
                rails += check ? 1 : 0;
            } else if (const auto* mesh = std::get_if<MeshPart>(&part)) {
                check = std::ranges::any_of(
                    mesh->grids, [](const Grid& g) { return g.normal.y > 0.5f && (g.du.y != 0.0f || g.dv.y != 0.0f); });
                ramps += check ? 1 : 0;
            }
            if (!check) {
                continue;
            }
            ArenaDef alone; // the part by itself, under the arena's palette
            alone.name = arena.name;
            alone.parts.push_back(part);
            for (const auto& v : allVertices(buildArenaVisual(alone))) {
                CAPTURE(int{v.color.r});
                CAPTURE(int{v.color.g});
                CAPTURE(int{v.color.b});
                CHECK(!warm(v.color));
            }
        }
    }
    CHECK(rails > 0); // Sky Docks' rails
    CHECK(ramps > 0); // Lava Isle's ramps
    // Today's Proving Grounds colours are warm, which is why it is left out: the rule's test of itself.
    CHECK(warm(pal::kRailTop));
    CHECK(warm(pal::kRampGentle));
    CHECK(warm(pal::kRampSteep));
    CHECK(!warm(pal::kRailSide));
    CHECK(warm(pal::kHazardHot));
}

TEST_CASE("props become one batch per kind present, in kind order, each instance as placed (D9)")
{
    ArenaDef arena;
    arena.props.push_back({PropKind::Crate, {1.0f, 0.0f, 2.0f}, 0.0f, 1.0f});
    arena.props.push_back({PropKind::Rock, {-4.0f, 0.5f, 3.0f}, 1.5707964f, 2.0f});
    arena.props.push_back({PropKind::Crate, {5.0f, 0.0f, -2.0f}, 3.1415927f, 0.5f});
    const ArenaVisual visual = buildArenaVisual(arena);
    CHECK(visual.chunks.empty()); // props are not chunks
    REQUIRE(visual.props.size() == 2);
    const PropBatch& rocks = visual.props[0];
    const PropBatch& crates = visual.props[1];
    CHECK(rocks.mesh.indices == kr::game::buildPropMesh(PropKind::Rock).indices);
    CHECK(crates.mesh.indices == kr::game::buildPropMesh(PropKind::Crate).indices);
    REQUIRE(rocks.instances.size() == 1);
    REQUIRE(crates.instances.size() == 2);
    CHECK(rocks.instances[0].position == Vec3{-4.0f, 0.5f, 3.0f});
    CHECK(rocks.instances[0].scale == 2.0f);
    CHECK(rocks.instances[0].sinYaw == doctest::Approx(1.0f));
    CHECK(rocks.instances[0].cosYaw == doctest::Approx(0.0f));
    CHECK(crates.instances[0].position == Vec3{1.0f, 0.0f, 2.0f});
    CHECK(crates.instances[0].sinYaw == 0.0f);
    CHECK(crates.instances[0].cosYaw == 1.0f);
    CHECK(crates.instances[1].position == Vec3{5.0f, 0.0f, -2.0f});
    CHECK(crates.instances[1].scale == 0.5f);
    CHECK(crates.instances[1].cosYaw == doctest::Approx(-1.0f));
}

TEST_CASE("Lava Isle and Sky Docks, as built, stay within D9's bounds: at most 6 batches and 400 props")
{
    for (const ArenaDef& arena : {lavaIsle(), skyDocks()}) {
        CAPTURE(arena.name);
        const ArenaVisual visual = buildArenaVisual(arena);
        CHECK(visual.props.size() <= 6);
        size_t instances = 0;
        for (const PropBatch& batch : visual.props) {
            CHECK(!batch.instances.empty());
            CHECK(problem(batch.mesh) == "");
            instances += batch.instances.size();
        }
        CHECK(instances <= 400);
        CHECK(instances == arena.props.size());
        for (const ArenaChunk& chunk : visual.chunks) {
            CHECK(problem(chunk.mesh) == "");
        }
    }
}

TEST_CASE("a lava box adds one chunk that casts no shadow: its top face, in molten hazard stripes")
{
    ArenaDef arena;
    arena.parts.emplace_back(BoxPart{{0.0f, -0.5f, 0.0f}, {30.0f, 0.5f, 30.0f}});
    const ArenaVisual plain = buildArenaVisual(arena);
    const Vec3 lo{40.0f, -4.0f, -9.0f}, hi{58.0f, -1.5f, 9.0f}; // 10 m off the deck: no edge of it drops in
    arena.features.hazards.push_back({lo, hi, HazardKind::Lava});
    const ArenaVisual visual = buildArenaVisual(arena);
    REQUIRE(visual.chunks.size() == plain.chunks.size() + 1);
    const ArenaChunk& lava = visual.chunks.back();
    CHECK(!lava.castsShadow);
    CHECK(problem(lava.mesh) == "");
    CHECK(area(lava.mesh) == doctest::Approx(18.0f * 18.0f).epsilon(1.0e-4)); // the whole top, once
    bool hot = false, glow = false;
    for (const auto& v : lava.mesh.vertices) {
        CHECK(v.position.y == hi.y);
        CHECK(v.position.x >= lo.x);
        CHECK(v.position.x <= hi.x);
        CHECK(v.position.z >= lo.z);
        CHECK(v.position.z <= hi.z);
        CHECK(v.normal == Vec3{0.0f, 1.0f, 0.0f});
        CHECK(v.color.r >= 220); // bright, and red-orange
        CHECK(v.color.r > v.color.g);
        CHECK(v.color.g > v.color.b);
        hot = hot || same(v.color, pal::kHazardHot);
        glow = glow || same(v.color, pal::kHazardGlow);
    }
    CHECK(hot); // striped: both molten tones
    CHECK(glow);
    CHECK(visual.boundsMax.x == hi.x); // the bounds take it in
    // Seen from above, the lava is where the box is.
    CHECK(drawnPoint(visual, {50.0f, kStart, 0.0f}, {0, -1, 0}).y == doctest::Approx(hi.y));
}

TEST_CASE("v1.1 P0-1: a void draws nothing of its own, but every open edge that drops into it gets the hazard band, "
          "hot and dark stripes 1.2 m wide on the deck; a rail along an edge takes the band away")
{
    ArenaDef arena;
    arena.parts.emplace_back(BoxPart{{0.0f, -0.5f, 0.0f}, {30.0f, 0.5f, 30.0f}}); // a 60 m deck, its top at 0
    const ArenaVisual plain = buildArenaVisual(arena);
    arena.features.hazards.push_back({{-60.0f, -12.0f, -60.0f}, {60.0f, -10.0f, 60.0f}, HazardKind::Void});
    const ArenaVisual open = buildArenaVisual(arena);
    REQUIRE(open.chunks.size() == plain.chunks.size() + 1);
    const ArenaChunk& band = open.chunks.back();
    CHECK(!band.castsShadow);
    CHECK(problem(band.mesh) == "");
    CHECK(area(band.mesh) == doctest::Approx(4.0f * 60.0f * 1.2f).epsilon(1.0e-3)); // four edges, each 60 m long
    bool hot = false, dark = false;
    for (const auto& v : band.mesh.vertices) {
        CHECK(v.position.y > 0.0f); // just above the deck
        CHECK(v.position.y <= 0.05f);
        CHECK(std::max(std::fabs(v.position.x), std::fabs(v.position.z)) >= 30.0f - 1.2f - 1.0e-4f);
        CHECK(std::max(std::fabs(v.position.x), std::fabs(v.position.z)) <= 30.0f + 1.0e-4f);
        hot = hot || same(v.color, pal::kHazardHot);
        dark = dark || same(v.color, pal::kHazardDark);
        CHECK((same(v.color, pal::kHazardHot) || same(v.color, pal::kHazardDark)));
    }
    CHECK(hot); // stripes, so it reads without colour too
    CHECK(dark);

    // A rail along the north edge (0.25 m thick, standing on the deck at its edge): that edge is safe, the rest not.
    arena.parts.emplace_back(BoxPart{{0.0f, 0.4f, 29.875f}, {30.0f, 0.4f, 0.125f}});
    const ArenaVisual railed = buildArenaVisual(arena);
    CHECK(area(railed.chunks.back().mesh) == doctest::Approx(3.0f * 60.0f * 1.2f).epsilon(1.0e-3));
    const auto colorAt = [&railed](float x, float z) { return drawnColor(railed, {x, kStart, z}, {0, -1, 0}); };
    CHECK(isHazard(colorAt(0.3f, -29.5f))); // the south edge
    CHECK(isHazard(colorAt(29.5f, 0.3f)));  // the east edge
    CHECK(!isHazard(colorAt(0.3f, 29.0f))); // in front of the rail
    CHECK(!isHazard(colorAt(0.3f, 0.3f)));  // the middle of the deck
}

TEST_CASE("v1.1 P0-1: an edge that drops onto more ground first, or meets a wall, is not lethal; nor is a narrow "
          "block's")
{
    ArenaDef arena;
    arena.parts.emplace_back(BoxPart{{0.0f, -0.5f, 0.0f}, {30.0f, 0.5f, 30.0f}});  // the deck
    arena.parts.emplace_back(BoxPart{{0.0f, 1.5f, 0.0f}, {8.0f, 1.5f, 8.0f}});     // a plateau on it, 3 m high
    arena.parts.emplace_back(BoxPart{{20.0f, 0.5f, 20.0f}, {1.0f, 0.5f, 1.5f}});   // a crate's plinth
    arena.parts.emplace_back(BoxPart{{0.0f, 0.6f, -30.6f}, {30.0f, 1.6f, 0.6f}});  // a wall along the south edge
    arena.parts.emplace_back(BoxPart{{45.0f, -0.5f, 0.0f}, {15.0f, 0.5f, 30.0f}}); // a second deck joined on the east
    arena.features.hazards.push_back({{-90.0f, -12.0f, -90.0f}, {90.0f, -10.0f, 90.0f}, HazardKind::Void});
    const ArenaVisual visual = buildArenaVisual(arena);
    const auto colorAt = [&visual](float x, float z) { return drawnColor(visual, {x, kStart, z}, {0, -1, 0}); };
    CHECK(!isHazard(colorAt(7.5f, 0.3f)));   // the plateau's edge: the deck catches you
    CHECK(!isHazard(colorAt(20.5f, 20.3f))); // the plinth's top: too narrow to drive on
    CHECK(!isHazard(colorAt(0.3f, -29.5f))); // the south edge, walled
    CHECK(!isHazard(colorAt(29.5f, 0.3f)));  // the join to the second deck
    CHECK(isHazard(colorAt(0.3f, 29.5f)));   // the north edge, open
    CHECK(isHazard(colorAt(59.5f, 0.3f)));   // the second deck's far edge, open
}

TEST_CASE("a jump pad and a teleporter are drawn inside their boxes, standing on the box's floor")
{
    const auto only = [](const ArenaDef& arena) {
        const ArenaVisual visual = buildArenaVisual(arena);
        for (const ArenaChunk& chunk : visual.chunks) {
            CHECK(problem(chunk.mesh) == "");
        }
        return allVertices(visual);
    };
    const auto inside = [](const std::vector<kr::game::Vertex>& vertices, Vec3 lo, Vec3 hi) {
        for (const auto& v : vertices) {
            CAPTURE(v.position.x);
            CAPTURE(v.position.y);
            CAPTURE(v.position.z);
            CHECK(v.position.x >= lo.x);
            CHECK(v.position.x <= hi.x);
            CHECK(v.position.y >= lo.y);
            CHECK(v.position.y <= hi.y);
            CHECK(v.position.z >= lo.z);
            CHECK(v.position.z <= hi.z);
        }
    };

    ArenaDef pad;
    const Vec3 padLo{10.0f, 0.0f, 10.0f}, padHi{14.0f, 2.0f, 14.0f};
    pad.features.pads.push_back({padLo, padHi, {0.0f, 9.0f, 12.0f}});
    const std::vector<kr::game::Vertex> plate = only(pad);
    REQUIRE(!plate.empty());
    inside(plate, padLo, padHi);
    float top = 0.0f;
    for (const auto& v : plate) {
        top = std::max(top, v.position.y);
    }
    CHECK(top <= padLo.y + 0.1f); // a plate on the floor, not a block to drive into

    // Narrow in x, so it is driven through along x: the frame faces that way (along x on a square box too).
    ArenaDef tele;
    const Vec3 teleLo{-50.0f, 0.0f, -50.0f}, teleHi{-48.0f, 3.0f, -44.0f};
    tele.features.teleporters.push_back({teleLo, teleHi, {20.0f, 0.0f, -20.0f}, 0.0f});
    const std::vector<kr::game::Vertex> frame = only(tele);
    REQUIRE(!frame.empty());
    inside(frame, teleLo, teleHi);
    float high = 0.0f;
    for (const auto& v : frame) {
        high = std::max(high, v.position.y);
    }
    CHECK(high >= teleLo.y + 2.0f); // a frame to drive through
    // An open ring: nothing drawn across its middle, where a kart's centre passes, from either way.
    const ArenaVisual visual = buildArenaVisual(tele);
    CHECK(std::isinf(drawnHit(visual, {-60.0f, 1.0f, -47.0f}, {1, 0, 0})));
    CHECK(std::isinf(drawnHit(visual, {-40.0f, 1.0f, -47.0f}, {-1, 0, 0})));
    CHECK(std::isfinite(drawnHit(visual, {-49.0f, kStart, -47.0f}, {0, -1, 0}))); // its top, seen from above
}
} // TEST_SUITE("game/arena-mesh")
