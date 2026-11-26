// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Spike S1's arena (spikes/s1/src/arena.cpp, Arena::build()) as data, in S1's order: the order is the BodyID order, and
// so the order of every sorted query (ADR-002 rule 2). 177 bodies in all.
#include "sim/world/ProvingGrounds.hpp"

#include <cstddef>

namespace kr::sim {

namespace {

// S1's open-site grid: two rows of four around kOpenX, 6 m apart in x and 12 m apart in z. Computed at compile time,
// so the yaws round the same way whatever the MXCSR of the thread that asks for the arena.
constexpr std::array<SpawnPoint, kMaxKarts> kSpawns = [] {
    std::array<SpawnPoint, kMaxKarts> spawns{};
    for (std::size_t seat = 0; seat < spawns.size(); ++seat) {
        const auto column = static_cast<float>(seat % 4);
        const auto row = static_cast<float>(seat / 4);
        spawns[seat] = {{proving::kOpenX - 9.0f + 6.0f * column, 0.0f, -6.0f + 12.0f * row},
                        0.8f * static_cast<float>(seat)};
    }
    return spawns;
}();

constexpr core::Vec3 kUp{0.0f, 1.0f, 0.0f};

// M3's 12 loot points (D11), on the coarse floor (y = 0), each at least 3 m from every spawn: four inside the open
// site that the scripted karts herd (within 14 m of its centre, between and beside the spawn rows), and eight in two
// rings around it, clear of the fine strips, the ramps, the bridge and the walls.
constexpr std::array<core::Vec3, 12> kLootPoints{{
    {proving::kOpenX - 6.0f, 0.0f, 0.0f},
    {proving::kOpenX + 6.0f, 0.0f, 0.0f},
    {proving::kOpenX, 0.0f, 12.0f},
    {proving::kOpenX, 0.0f, -12.0f},
    {proving::kOpenX - 30.0f, 0.0f, 30.0f},
    {proving::kOpenX - 30.0f, 0.0f, -30.0f},
    {proving::kOpenX + 30.0f, 0.0f, 30.0f},
    {proving::kOpenX + 30.0f, 0.0f, -30.0f},
    {proving::kOpenX - 40.0f, 0.0f, 0.0f},
    {proving::kOpenX + 40.0f, 0.0f, 0.0f},
    {proving::kOpenX, 0.0f, 50.0f},
    {proving::kOpenX, 0.0f, -50.0f},
}};

// The floor: one coarse mesh over the whole area (4 m cells), with holes where the three fine strips and the dense
// patch go, so that those are the only surface there.
MeshPart floorMesh()
{
    using namespace proving;
    Grid g;
    g.origin = {-200.0f, 0.0f, -280.0f};
    g.du = {4.0f, 0.0f, 0.0f};
    g.dv = {0.0f, 0.0f, 4.0f};
    g.nu = 100;
    g.nv = 110;
    g.normal = kUp;
    g.seed = 1;
    g.holes = {{kStripX0, kSeamZ0, kStripX1, kSeamZ1},
               {kStripX0, kSliverZ0, kStripX1, kSliverZ1},
               {kStripX0, kTileZ0, kStripX1, kTileZ1},
               {kDenseX0, kDenseZ0, kDenseX0 + kDenseSize, kDenseZ0 + kDenseSize}};
    return MeshPart{{g}};
}

// A flat strip of `nu` x `nv` square cells of side `cell`, from (x0, 0, z0), facing up. `jitter` moves the interior
// vertices within the plane, which makes thin sliver triangles that are still flat.
MeshPart flatStrip(float x0, float z0, float cell, int nu, int nv, float jitter, uint32_t seed)
{
    Grid g;
    g.origin = {x0, 0.0f, z0};
    g.du = {cell, 0.0f, 0.0f};
    g.dv = {0.0f, 0.0f, cell};
    g.nu = nu;
    g.nv = nv;
    g.normal = kUp;
    g.jitter = jitter;
    g.seed = seed;
    return MeshPart{{g}};
}

// The bridge deck: a closed slab, one mesh of six grids (1 m cells on top and bottom, the sides one cell high), so that
// a probe from below meets back faces and the edges are concave and convex both.
MeshPart bridgeSlab()
{
    using namespace proving;
    constexpr float top = kBridgeTop;
    constexpr float bottom = kBridgeTop - kBridgeThick; // rounds, so it is a compile-time constant
    constexpr int nx = static_cast<int>(kBridgeX1 - kBridgeX0);
    constexpr int nz = static_cast<int>(kBridgeZ1 - kBridgeZ0);
    const core::Vec3 alongX{1.0f, 0.0f, 0.0f}, alongZ{0.0f, 0.0f, 1.0f}, alongY{0.0f, kBridgeThick, 0.0f};

    MeshPart slab;
    const auto add = [&slab](core::Vec3 origin, core::Vec3 du, core::Vec3 dv, int nu, int nv, core::Vec3 normal,
                             uint32_t seed) {
        Grid g;
        g.origin = origin;
        g.du = du;
        g.dv = dv;
        g.nu = nu;
        g.nv = nv;
        g.normal = normal;
        g.seed = seed;
        slab.grids.push_back(g);
    };
    add({kBridgeX0, top, kBridgeZ0}, alongX, alongZ, nx, nz, kUp, 4);
    add({kBridgeX0, bottom, kBridgeZ0}, alongX, alongZ, nx, nz, -kUp, 5);
    add({kBridgeX0, bottom, kBridgeZ0}, alongX, alongY, nx, 1, {0.0f, 0.0f, -1.0f}, 6);
    add({kBridgeX0, bottom, kBridgeZ1}, alongX, alongY, nx, 1, {0.0f, 0.0f, 1.0f}, 7);
    add({kBridgeX0, bottom, kBridgeZ0}, alongZ, alongY, nz, 1, {-1.0f, 0.0f, 0.0f}, 8);
    add({kBridgeX1, bottom, kBridgeZ0}, alongZ, alongY, nz, 1, {1.0f, 0.0f, 0.0f}, 9);
    return slab;
}

// A wall of fine triangles, one-sided, with no volume behind it: 0.25 m cells in x and y, facing +z.
MeshPart meshWall()
{
    using namespace proving;
    Grid g;
    g.origin = {kWallX0, 0.0f, kMeshWallFaceZ};
    g.du = {0.25f, 0.0f, 0.0f};
    g.dv = {0.0f, 0.25f, 0.0f};
    g.nu = 640;
    g.nv = 12;
    g.normal = {0.0f, 0.0f, 1.0f};
    g.seed = 10;
    return MeshPart{{g}};
}

// The dense bumpy patch: 0.025 m cells with +-1.5 cm of noise, split over four mesh bodies so that a chassis on their
// shared corner meets hundreds of triangles from several bodies at once.
MeshPart densePatchQuarter(int quarter)
{
    using namespace proving;
    constexpr float half = 0.5f * kDenseSize;
    constexpr int cells = static_cast<int>(half / kDenseCell + 0.5f);
    Grid g;
    g.origin = {kDenseX0 + half * static_cast<float>(quarter % 2), 0.0f,
                kDenseZ0 + half * static_cast<float>(quarter / 2)};
    g.du = {kDenseCell, 0.0f, 0.0f};
    g.dv = {0.0f, 0.0f, kDenseCell};
    g.nu = g.nv = cells;
    g.normal = kUp;
    g.seed = 11;
    g.noise = HeightNoise::DensePatch;
    return MeshPart{{g}};
}

} // namespace

ArenaDef provingGrounds()
{
    // Every number here is exact in binary floating point (sums and halves of multiples of 0.25 m) or a constexpr, so
    // the arena is the same bits whatever MXCSR the caller's thread was left in. (The "world build ignores the
    // caller's MXCSR" test builds it in a hostile state and compares query results.) The Jolt build that follows is
    // what runs under a guard.
    using namespace proving;

    ArenaDef arena;
    arena.name = "proving-grounds";
    arena.spawns = kSpawns;
    arena.lootPoints.assign(kLootPoints.begin(), kLootPoints.end());
    auto& parts = arena.parts;
    parts.reserve(177);

    parts.emplace_back(floorMesh());                                            // 1
    parts.emplace_back(flatStrip(kStripX0, kSeamZ0, 0.25f, 320, 32, 0.0f, 2));  // 2: the seam strip
    parts.emplace_back(flatStrip(kStripX0, kSliverZ0, 0.5f, 160, 16, 0.2f, 3)); // 3: the sliver strip
    // 80 separate 1 m tiles: seams between bodies, with convex-radius edges.
    for (int i = 0; i < 80; ++i) {
        parts.emplace_back(BoxPart{{kStripX0 + 0.5f + static_cast<float>(i), -0.25f, 0.5f * (kTileZ0 + kTileZ1)},
                                   {0.5f, 0.25f, 0.5f * (kTileZ1 - kTileZ0)}}); // 4-83
    }
    for (std::size_t r = 0; r < kRampZ.size(); ++r) {
        parts.emplace_back(WedgePart{{kRampX0, 0.0f, kRampZ[r]}, kRampLen, kRampHalfW, kRampDeg[r]}); // 84-86
    }
    parts.emplace_back(bridgeSlab()); // 87
    constexpr float railX = 0.5f * (kBridgeX0 + kBridgeX1);
    constexpr float railY = kBridgeTop + 0.5f * kRailHeight;
    constexpr float railZ0 = kBridgeZ0 + 0.5f * kRailThick; // these two round: 0.1 is not a binary fraction
    constexpr float railZ1 = kBridgeZ1 - 0.5f * kRailThick;
    constexpr core::Vec3 railHalf{0.5f * (kBridgeX1 - kBridgeX0), 0.5f * kRailHeight, 0.5f * kRailThick};
    parts.emplace_back(BoxPart{{railX, railY, railZ0}, railHalf}); // 88
    parts.emplace_back(BoxPart{{railX, railY, railZ1}, railHalf}); // 89
    // The 1 m ledge.
    parts.emplace_back(BoxPart{{0.5f * (kLedgeX0 + kLedgeX1), 0.5f * kLedgeTop, 0.5f * (kLedgeZ0 + kLedgeZ1)},
                               {0.5f * (kLedgeX1 - kLedgeX0), 0.5f * kLedgeTop, 0.5f * (kLedgeZ1 - kLedgeZ0)}}); // 90
    // The long wall: one box whose face, at kWallFaceZ, looks towards +z.
    parts.emplace_back(BoxPart{{0.5f * (kWallX0 + kWallX1), 0.5f * kWallHeight, kWallFaceZ - 0.5f},
                               {0.5f * (kWallX1 - kWallX0), 0.5f * kWallHeight, 0.5f}}); // 91
    // A wall of 80 abutting 2 m boxes: a rounded vertical seam every 2 m.
    for (int i = 0; i < 80; ++i) {
        parts.emplace_back(
            BoxPart{{kWallX0 + 1.0f + 2.0f * static_cast<float>(i), 0.5f * kWallHeight, kSegWallFaceZ - 0.5f},
                    {1.0f, 0.5f * kWallHeight, 0.5f}}); // 92-171
    }
    parts.emplace_back(meshWall()); // 172
    for (int quarter = 0; quarter < 4; ++quarter) {
        parts.emplace_back(densePatchQuarter(quarter)); // 173-176
    }
    // The end wall that closes the long wall at kCornerX, a concave inside corner. Created last.
    parts.emplace_back(
        BoxPart{{kCornerX + 0.5f, 0.5f * kWallHeight, kWallFaceZ + 10.0f}, {0.5f, 0.5f * kWallHeight, 10.0f}}); // 177
    return arena;
}

} // namespace kr::sim
