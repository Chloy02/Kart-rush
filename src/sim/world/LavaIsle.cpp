// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Lava Isle (M6 D8), drawn for this project. A 96 m square island at y 0 in a lava sea, inside a 1.2 m rim wall:
//   - in the middle, an 18 m square pit (a hole in the floor) with lava from -4 m to -1.5 m, and a 4 m square basalt
//     spire rising from its floor to +8 m (v1.1 P1-6);
//   - in each corner, a 14 m square plateau, 3 m high, with a parapet on its two outer edges; two 15 degree ramps, 9 m
//     wide (M6 FX4: 6 m before), meet at its inner corner, each a grid whose du runs up the slope, closed at its sides;
//   - 8 spawns, two per side, each facing out to the rim;
//   - 16 loot points: one on each plateau, one at the middle of each side, one off each corner of the pit, and one in
//     each corner of the outer road (v1.2);
//   - props: lamps on the rim, a pillar on each plateau's outer corner, rocks in the pit's lava.
// The north-east quarter is written out; the rest is that quarter turned about the centre. A turn is a swap and a
// negation, and every other number is a constexpr, so the arena is the same bits whatever the caller's MXCSR.
#include "sim/world/LavaIsle.hpp"

#include "core/MathUtil.hpp"
#include "core/Vec3.hpp"
#include "sim/world/Arenas.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace kr::sim {

namespace {

using namespace lava;
using core::Vec3;

constexpr Vec3 kUp{0.0f, 1.0f, 0.0f};

// `quarters` quarter turns about the centre: north goes to east, east to south.
constexpr Vec3 turn(Vec3 v, int quarters)
{
    for (int i = 0; i < quarters; ++i) {
        v = {v.z, v.y, -v.x};
    }
    return v;
}

// The yaw after `quarters` turns of a thing facing yaw 0 (north): north, east, south, west.
constexpr std::array<float, 4> kQuarterYaw{0.0f, core::kHalfPi, core::kPi, -core::kHalfPi};

constexpr BoxPart turnBox(BoxPart b, int quarters)
{
    const Vec3 h = b.halfExtents;
    return {turn(b.center, quarters), quarters % 2 == 0 ? h : Vec3{h.z, h.y, h.x}};
}

// A box from its corners: x0 to x1, y0 to y1, z0 to z1.
constexpr BoxPart box(Vec3 lo, Vec3 hi)
{
    return {0.5f * (lo + hi), 0.5f * (hi - lo)};
}

// The north-east quarter's boxes: the north rim wall (from the west corner to the east wall, so the four walls make
// a pinwheel with no overlap), the plateau, and its parapets on the north and east edges.
constexpr std::array<BoxPart, 4> kQuarterBoxes{
    box({-kIslandHalf, kRimBottom, kRimInner}, {kRimInner, kRimTop, kIslandHalf}),
    box({kPlateauNear, 0.0f, kPlateauNear}, {kPlateauFar, kPlateauTop, kPlateauFar}),
    box({kPlateauNear, kPlateauTop, kPlateauFar - 1.0f}, {kPlateauFar, kParapetTop, kPlateauFar}),
    box({kPlateauFar - 1.0f, kPlateauTop, kPlateauNear}, {kPlateauFar, kParapetTop, kPlateauFar - 1.0f}),
};

// A ramp rising east onto the west face of the north-east plateau, its south side on the plateau's south edge: 4
// cells up the slope (each 2.8125 m along x and 0.75 m up, exact in binary) by 3 across (3 m each). The unit normal of
// a rise of 3 over 11.25.
constexpr int kRampCells = 4, kRampAcross = 3;
constexpr Vec3 kRampFoot{kPlateauNear - kRampRun, 0.0f, kPlateauNear};
constexpr Vec3 kRampUp{kRampRun / kRampCells, kPlateauTop / kRampCells, 0.0f};
constexpr Vec3 kRampNormal{-0.25766265f, 0.96623494f, 0.0f};

Grid grid(Vec3 origin, Vec3 du, Vec3 dv, int nu, int nv, Vec3 normal, uint32_t seed)
{
    Grid g;
    g.origin = origin;
    g.du = du;
    g.dv = dv;
    g.nu = nu;
    g.nv = nv;
    g.normal = normal;
    g.seed = seed;
    return g;
}

Grid turnGrid(Grid g, int quarters)
{
    g.origin = turn(g.origin, quarters);
    g.du = turn(g.du, quarters);
    g.dv = turn(g.dv, quarters);
    g.normal = turn(g.normal, quarters);
    return g;
}

MeshPart turnMesh(MeshPart m, int quarters)
{
    for (Grid& g : m.grids) {
        g = turnGrid(g, quarters);
    }
    return m;
}

// The slope and its two sides, which are closed: each side is a vertical parallelogram from the slope's edge down by
// the plateau's height, so its part above the floor is the triangle under the slope and the rest is hidden below.
MeshPart eastRamp()
{
    constexpr Vec3 across{0.0f, 0.0f, kRampWidth / kRampAcross};
    constexpr Vec3 down{0.0f, -kPlateauTop, 0.0f};
    constexpr Vec3 farSide = kRampFoot + across * static_cast<float>(kRampAcross);
    return MeshPart{{grid(kRampFoot, kRampUp, across, kRampCells, kRampAcross, kRampNormal, 20),
                     grid(kRampFoot, kRampUp, down, kRampCells, 1, {0.0f, 0.0f, -1.0f}, 21),
                     grid(farSide, kRampUp, down, kRampCells, 1, {0.0f, 0.0f, 1.0f}, 22)}};
}

// eastRamp mirrored in the diagonal x = z: the ramp rising north onto the plateau's south face.
MeshPart northRamp()
{
    MeshPart ramp = eastRamp();
    const auto mirror = [](Vec3 v) { return Vec3{v.z, v.y, v.x}; };
    for (Grid& g : ramp.grids) {
        g.origin = mirror(g.origin);
        g.du = mirror(g.du);
        g.dv = mirror(g.dv);
        g.normal = mirror(g.normal);
        g.seed += 10;
    }
    return ramp;
}

// One body: the floor, with the pit as a hole (3 m cells, so the hole's edges are cell edges), the pit's floor, and its
// four walls facing in.
MeshPart floorAndPit()
{
    constexpr int floorCells = static_cast<int>(2.0f * kIslandHalf / kFloorCell);
    constexpr int pitCells = static_cast<int>(2.0f * kPitHalf / kFloorCell);
    constexpr Vec3 alongX{kFloorCell, 0.0f, 0.0f}, alongZ{0.0f, 0.0f, kFloorCell};
    MeshPart floor;
    Grid ground = grid({-kIslandHalf, 0.0f, -kIslandHalf}, alongX, alongZ, floorCells, floorCells, kUp, 1);
    ground.holes = {{-kPitHalf, -kPitHalf, kPitHalf, kPitHalf}};
    floor.grids.push_back(ground);
    floor.grids.push_back(grid({-kPitHalf, kPitFloor, -kPitHalf}, alongX, alongZ, pitCells, pitCells, kUp, 2));
    const Grid northWall =
        grid({-kPitHalf, kPitFloor, kPitHalf}, alongX, {0.0f, -kPitFloor, 0.0f}, pitCells, 1, {0.0f, 0.0f, -1.0f}, 3);
    for (int q = 0; q < 4; ++q) {
        floor.grids.push_back(turnGrid(northWall, q));
    }
    return floor;
}

// Two per side, 14 m apart and 22 m out from the centre, facing out to the rim. Seats 0-3 take one on each side,
// opposite sides first, so two karts start across the pit from each other.
constexpr std::array<SpawnPoint, kMaxKarts> kSpawns = [] {
    constexpr std::array<int, 4> sides{0, 2, 1, 3};
    std::array<SpawnPoint, kMaxKarts> spawns{};
    for (std::size_t seat = 0; seat < spawns.size(); ++seat) {
        const int side = sides[seat % 4];
        const float x = seat < 4 ? -7.0f : 7.0f;
        spawns[seat] = {turn({x, 0.0f, 22.0f}, side), kQuarterYaw[static_cast<std::size_t>(side)]};
    }
    return spawns;
}();

// One on each plateau's middle, one at the middle of each side, one off each corner of the pit (4 m out from both of
// its edges), and (v1.2, P1-7) one in each corner of the outer road, behind its plateau.
constexpr std::array<Vec3, 16> kLootPoints = [] {
    constexpr std::array<Vec3, 4> quarter{
        {{32.0f, kPlateauTop, 32.0f}, {0.0f, 0.0f, 40.0f}, {13.0f, 0.0f, 13.0f}, {43.0f, 0.0f, 43.0f}}};
    std::array<Vec3, 16> points{};
    for (std::size_t kind = 0; kind < quarter.size(); ++kind) {
        for (int q = 0; q < 4; ++q) {
            points[kind * 4 + static_cast<std::size_t>(q)] = turn(quarter[kind], q);
        }
    }
    return points;
}();

// The pit's lava, then the sea's: four boxes in a pinwheel round the island, from kSeaBottom to the lava's top.
constexpr std::array<HazardBox, 5> kHazards = [] {
    std::array<HazardBox, 5> hazards{};
    hazards[0] = {{-kPitHalf, kPitFloor, -kPitHalf}, {kPitHalf, kLavaTop, kPitHalf}, HazardKind::Lava};
    for (int q = 0; q < 4; ++q) {
        const Vec3 a = turn({-kSeaHalf, kSeaBottom, kIslandHalf}, q), b = turn({kIslandHalf, kLavaTop, kSeaHalf}, q);
        hazards[static_cast<std::size_t>(q) + 1] = {
            {a.x < b.x ? a.x : b.x, kSeaBottom, a.z < b.z ? a.z : b.z},
            {a.x < b.x ? b.x : a.x, kLavaTop, a.z < b.z ? b.z : a.z},
            HazardKind::Lava,
        };
    }
    return hazards;
}();

// Visual only (D9), so none stands where a kart can touch it: two lamps on each rim wall, facing in; a pillar on each
// plateau's outer parapet corner; a rock rising out of the pit's lava in each quarter. A scale is about the prop's
// size in metres.
constexpr std::array<PropPlacement, 16> kProps = [] {
    constexpr float wallMiddle = 0.5f * (kRimInner + kIslandHalf), cornerMiddle = kPlateauFar - 0.5f;
    std::array<PropPlacement, 16> props{};
    for (int q = 0; q < 4; ++q) {
        const auto i = static_cast<std::size_t>(q);
        props[i] = {PropKind::Lamp, turn({-20.0f, kRimTop, wallMiddle}, q), kQuarterYaw[(i + 2) % 4], 1.0f};
        props[4 + i] = {PropKind::Lamp, turn({20.0f, kRimTop, wallMiddle}, q), kQuarterYaw[(i + 2) % 4], 1.0f};
        props[8 + i] = {PropKind::Pillar, turn({cornerMiddle, kParapetTop, cornerMiddle}, q), kQuarterYaw[i], 1.0f};
        props[12 + i] = {PropKind::Rock, turn({5.0f, kPitFloor, 2.5f}, q), kQuarterYaw[i], 3.0f};
    }
    return props;
}();

} // namespace

ArenaDef lavaIsle()
{
    ArenaDef a;
    a.name = "lava-isle";
    a.arenaDriving = true;
    a.spawns = kSpawns;
    a.lootPoints.assign(kLootPoints.begin(), kLootPoints.end());
    a.features.hazards.assign(kHazards.begin(), kHazards.end());
    a.props.assign(kProps.begin(), kProps.end());
    a.parts.reserve(2 + 4 * (kQuarterBoxes.size() + 2));
    a.parts.emplace_back(floorAndPit());
    const MeshPart east = eastRamp(), north = northRamp();
    for (int q = 0; q < 4; ++q) {
        for (const BoxPart& b : kQuarterBoxes) {
            a.parts.emplace_back(turnBox(b, q));
        }
        a.parts.emplace_back(turnMesh(east, q));
        a.parts.emplace_back(turnMesh(north, q));
    }
    // The spire comes last, so every other body keeps its id.
    a.parts.emplace_back(box({-kSpireHalf, kPitFloor, -kSpireHalf}, {kSpireHalf, kSpireTop, kSpireHalf}));
    return a;
}

} // namespace kr::sim
