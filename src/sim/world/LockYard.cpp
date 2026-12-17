// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Lock Yard (v1.2 Task 2, the arena report's P2-1), drawn for this project: a drained canal lock yard, an 84 m square
// inside a 2 m wall, with nothing lethal in it and nothing overhead (there is no camera collision):
//   - in the middle, the keeper's deck, 24 m square and 3 m high, sloped on all four sides and corners down to a 42 m
//     foot; the landmark, a 2 m square gate tower 9 m tall, in its middle;
//   - between the deck's foot and each wall, a drained lock basin 21 m wide, 24 m long and 2.5 m deep (a hole in the
//     ground), with a ramp across its full width at each end, so it is a lane with a way out at either end; the deck's
//     slope drops into it on its inner side;
//   - in each corner a yard, 30 m square, that holds the ends of two basins and the foot of a corner of the deck, which
//     karts drive up and down; a 45 degree wall across the yard's corner;
//   - 8 spawns, two per yard, facing west (a quarter turn on, the next yard's face south, and so on): one into a basin,
//     one up the deck's corner; 16 loot points on three levels: 4 on the deck, 8 in the yards, one on each basin's
//     floor;
//   - a kerb on the deck's foot beside each basin ramp's top (LockYard.hpp says why);
//   - props: lamps on the walls and the tower, buoys laid up on the walls over the basins.
// The north quarter is written out; the rest is that quarter turned about the centre. A turn is a swap and a negation,
// and every other number is a constexpr, so the arena is the same bits whatever the caller's MXCSR.
#include "sim/world/LockYard.hpp"

#include "core/MathUtil.hpp"
#include "core/Vec3.hpp"
#include "sim/world/Arenas.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace kr::sim {

namespace {

using namespace lock;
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

// The north wall, from the west corner to the east wall's inner face, so the four walls make a pinwheel.
constexpr BoxPart kNorthWall =
    box({-kYardHalf - kWallThick, kWallBottom, kYardHalf}, {kYardHalf, kWallTop, kYardHalf + kWallThick});
constexpr BoxPart kDeck = box({-kDeckHalf, 0.0f, -kDeckHalf}, {kDeckHalf, kDeckTop, kDeckHalf});
constexpr BoxPart kTower = box({-kTowerHalf, kDeckTop, -kTowerHalf}, {kTowerHalf, kTowerTop, kTowerHalf});

// The north basin's kerbs, on the deck's foot at its inner edge beside each ramp's top, down to the ground's level.
constexpr std::array<BoxPart, 2> kKerbs{
    box({-kBasinHalfLength, 0.0f, kBasinZ0 - kKerbThick}, {-kBasinHalfLength + kKerbLength, kKerbTop, kBasinZ0}),
    box({kBasinHalfLength - kKerbLength, 0.0f, kBasinZ0 - kKerbThick}, {kBasinHalfLength, kKerbTop, kBasinZ0})};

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

// The unit normals of a rise of 1 over 3 (the deck's slopes) and of 2.5 over 8 (the basins' ramps), as literals: no
// libm.
constexpr float kSlopeUp = 0.94868330f, kSlopeOut = 0.31622777f;
constexpr float kRampUp = 0.95447998f, kRampOut = 0.29827499f;

// The deck's north side: its slope, a trapezoid from the deck's 24 m edge down to the foot's 48 m edge, as two
// parallelograms on the same plane, one leaning east and one west (a grid is a parallelogram); each covers its half of
// the trapezoid and they overlap in the middle. Their outer edges are the hips the corners' slopes share with the east
// and west sides'. 8 cells of 3 m along the edge by 3 down, each 3 m out, 1 m down and 3 m sideways (exact in binary).
MeshPart northSlope()
{
    constexpr int along = 8, down = 3;
    constexpr Vec3 top{-kDeckHalf, kDeckTop, kDeckHalf}, edge{2.0f * kDeckHalf / along, 0.0f, 0.0f};
    constexpr float step = kSlopeRun / down, drop = -kDeckTop / down;
    constexpr Vec3 normal{0.0f, kSlopeUp, kSlopeOut};
    return MeshPart{{grid(top, edge, {step, drop, step}, along, down, normal, 30),
                     grid(top, edge, {-step, drop, step}, along, down, normal, 31)}};
}

// The north basin's grids, in the ground's hole: its west ramp, its floor and its east ramp, each 7 cells (3 m) across;
// the ramps 4 cells down (each 2 m along and 0.625 m down, exact in binary), the floor 2 cells of 4 m; and its inner
// side, a wall facing into it from the floor to the deck's foot. The north wall closes its outer side.
void addNorthBasin(MeshPart& m)
{
    constexpr int cells = 4, across = 7, floorCells = 2;
    constexpr float floorStart = -kBasinHalfLength + kBasinRampRun, floorEnd = kBasinHalfLength - kBasinRampRun;
    constexpr Vec3 side{0.0f, 0.0f, (kYardHalf - kBasinZ0) / across};
    constexpr float run = kBasinRampRun / cells, rise = -kBasinFloor / cells;
    m.grids.push_back(grid({floorStart, kBasinFloor, kBasinZ0}, {-run, rise, 0.0f}, side, cells, across,
                           {kRampOut, kRampUp, 0.0f}, 40));
    m.grids.push_back(grid({floorStart, kBasinFloor, kBasinZ0}, {(floorEnd - floorStart) / floorCells, 0.0f, 0.0f},
                           side, floorCells, across, kUp, 41));
    m.grids.push_back(grid({floorEnd, kBasinFloor, kBasinZ0}, {run, rise, 0.0f}, side, cells, across,
                           {-kRampOut, kRampUp, 0.0f}, 42));
    constexpr int wallCells = static_cast<int>(2.0f * kBasinHalfLength / kFloorCell);
    m.grids.push_back(grid({-kBasinHalfLength, kBasinFloor, kBasinZ0}, {kFloorCell, 0.0f, 0.0f},
                           {0.0f, -kBasinFloor, 0.0f}, wallCells, 1, {0.0f, 0.0f, 1.0f}, 43));
}

// One body: the ground, with the deck's foot and the four basins as holes (3 m cells, so the holes' edges are cell
// edges), the basins, and the four corner walls.
MeshPart groundAndBasins()
{
    constexpr int cells = static_cast<int>(2.0f * kYardHalf / kFloorCell);
    MeshPart ground;
    Grid g =
        grid({-kYardHalf, 0.0f, -kYardHalf}, {kFloorCell, 0.0f, 0.0f}, {0.0f, 0.0f, kFloorCell}, cells, cells, kUp, 1);
    g.holes.push_back({-kFootHalf, -kFootHalf, kFootHalf, kFootHalf});
    for (int q = 0; q < 4; ++q) {
        const Vec3 a = turn({-kBasinHalfLength, 0.0f, kBasinZ0}, q), b = turn({kBasinHalfLength, 0.0f, kYardHalf}, q);
        g.holes.push_back({a.x < b.x ? a.x : b.x, a.z < b.z ? a.z : b.z, a.x < b.x ? b.x : a.x, a.z < b.z ? b.z : a.z});
    }
    ground.grids.push_back(g);
    MeshPart basin;
    addNorthBasin(basin);
    // The north-east corner's wall, from the ground to the walls' top, facing into the yard.
    basin.grids.push_back(grid({kYardHalf - kChamferLeg, 0.0f, kYardHalf}, {kChamferLeg, 0.0f, -kChamferLeg},
                               {0.0f, kWallTop, 0.0f}, 1, 1, {-0.70710678f, 0.0f, -0.70710678f}, 50));
    for (int q = 0; q < 4; ++q) {
        for (const Grid& b : turnMesh(basin, q).grids) {
            ground.grids.push_back(b);
        }
    }
    return ground;
}

// The deck's four slopes, one body.
MeshPart deckSlopes()
{
    const MeshPart north = northSlope();
    MeshPart slopes;
    for (int q = 0; q < 4; ++q) {
        for (const Grid& s : turnMesh(north, q).grids) {
            slopes.grids.push_back(s);
        }
    }
    return slopes;
}

// The north-east yard's two, both facing west: one into the north basin's east ramp, one up the deck's corner. Seats
// 0-3 take the first, opposite yards first, so two karts start across the arena from each other; seats 4-7 the second.
constexpr std::array<SpawnPoint, kMaxKarts> kSpawns = [] {
    constexpr std::array<int, 4> quarters{0, 2, 1, 3};
    constexpr std::array<Vec3, 2> places{{{17.0f, 0.0f, 33.0f}, {33.0f, 0.0f, 16.0f}}};
    std::array<SpawnPoint, kMaxKarts> spawns{};
    for (std::size_t seat = 0; seat < spawns.size(); ++seat) {
        const int q = quarters[seat % 4];
        const auto yaw = static_cast<std::size_t>(q + 3) % 4; // west, turned
        spawns[seat] = {turn(places[seat / 4], q), kQuarterYaw[yaw]};
    }
    return spawns;
}();

// Per quarter: one on the deck, two in the north-east yard on the lines out of the basins' ends, and one in the middle
// of the basin's floor.
constexpr std::array<Vec3, 16> kLootPoints = [] {
    constexpr std::array<Vec3, 4> quarter{
        {{7.0f, kDeckTop, 7.0f}, {25.0f, 0.0f, 37.0f}, {37.0f, 0.0f, 25.0f}, {0.0f, kBasinFloor, 31.5f}}};
    std::array<Vec3, 16> points{};
    for (std::size_t kind = 0; kind < quarter.size(); ++kind) {
        for (int q = 0; q < 4; ++q) {
            points[kind * 4 + static_cast<std::size_t>(q)] = turn(quarter[kind], q);
        }
    }
    return points;
}();

// Visual only (D9), each on a box's top so no kart drives through one: two lamps on each wall beyond the basin's ends
// and two buoys (laid up out of the drained basin) over it, facing in, and a lamp on each corner of the tower's top,
// facing out.
constexpr std::array<PropPlacement, 20> kProps = [] {
    constexpr float wallMiddle = kYardHalf + 0.5f * kWallThick, towerCorner = kTowerHalf - 0.5f;
    std::array<PropPlacement, 20> props{};
    for (int q = 0; q < 4; ++q) {
        const auto i = static_cast<std::size_t>(q);
        const float in = kQuarterYaw[(i + 2) % 4];
        props[i] = {PropKind::Lamp, turn({-27.0f, kWallTop, wallMiddle}, q), in, 1.0f};
        props[4 + i] = {PropKind::Lamp, turn({27.0f, kWallTop, wallMiddle}, q), in, 1.0f};
        props[8 + i] = {PropKind::Buoy, turn({-6.0f, kWallTop, wallMiddle}, q), in, 1.0f};
        props[12 + i] = {PropKind::Buoy, turn({6.0f, kWallTop, wallMiddle}, q), in, 1.0f};
        props[16 + i] = {PropKind::Lamp, turn({towerCorner, kTowerTop, towerCorner}, q),
                         kQuarterYaw[i] + 0.25f * core::kPi, 1.0f};
    }
    return props;
}();

} // namespace

ArenaDef lockYard()
{
    ArenaDef a;
    a.name = "lock-yard";
    a.arenaDriving = true; // v1.2: the corridor- and edge-aware bot driving (ADR-006)
    a.spawns = kSpawns;
    a.lootPoints.assign(kLootPoints.begin(), kLootPoints.end());
    a.props.assign(kProps.begin(), kProps.end());
    a.parts.reserve(4 + 4 * (1 + kKerbs.size()));
    a.parts.emplace_back(groundAndBasins());
    a.parts.emplace_back(deckSlopes());
    a.parts.emplace_back(kDeck);
    a.parts.emplace_back(kTower);
    for (int q = 0; q < 4; ++q) {
        a.parts.emplace_back(turnBox(kNorthWall, q));
        for (const BoxPart& b : kKerbs) {
            a.parts.emplace_back(turnBox(b, q));
        }
    }
    return a;
}

} // namespace kr::sim
