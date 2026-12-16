// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The arena's navigation (M4 D6, D7): a Recast navmesh of the arena's parts, with its hazard, pad and teleporter boxes
// cut out (M6 D11), reduced to a graph of its polygons with all-pairs next-hop and distance tables, and the per-bot
// Detour queries on it. Recast and Detour types stay in src/bots/*.cpp (pimpl). Task 2 owns this header in wave A:
// additions only.
#pragma once

#include "core/Vec3.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/world/ArenaDef.hpp"

#include <cstdint>
#include <memory>

namespace kr::bots {

inline constexpr int kMaxNavNodes = 512;
inline constexpr uint16_t kNoNode = 0xFFFF;
inline constexpr float kSnapRadius = 3.0f; // m: how far NavQuery snaps a point onto the mesh

struct NavConfig { // D6's defaults
    float cellSize = 0.5f, cellHeight = 0.2f;
    float walkableSlopeDeg = 40.0f, walkableHeight = 1.2f, walkableClimb = 0.4f;
    float crossTrack = 1.0f;                     // m, added to HandlingDef::chassisRadius for the erosion
    float maxEdgeLen = 24.0f;                    // m
    float maxSimplificationError = 1.3f;         // cells
    int minRegionSide = 8, mergeRegionSide = 20; // cells; Recast gets their squares
    int maxVertsPerPoly = 6;
    float areaCell = 24.0f;      // m: the area-id checkerboard's square (B1); bounds every polygon. 0: no cells
    int maxNodes = kMaxNavNodes; // the cap; a test lowers it to prove the throw (review I6)
};

class NavGraph;

// NavQuery::edgeDistance's reading (M6 FX1): the distance, which it converts to as the float it was, and the graph it
// was read on when that graph has a ground map, so that the drive can keep off the lethal ground near the kart.
// shortcut: the map rides on the reading because the brain hands the drive nothing else; once BotBrain is free, give
// DriveTarget the graph itself.
struct EdgeReading {
    float distance = 1e9f;
    const NavGraph* ground = nullptr;
    constexpr EdgeReading(float d = 1e9f, const NavGraph* g = nullptr) : distance(d), ground(g) {} // NOLINT: implicit
    constexpr operator float() const { return distance; }                                          // NOLINT: implicit
};

struct NavBuildStats {
    int nodes = 0, triangles = 0, components = 0;
    float largestArea = 0; // m2, the largest polygon's horizontal area
    double buildMs = 0;    // reported only
};

class NavGraph {
  public:
    // Holds core::ScopedSimFpState. Throws std::runtime_error when Recast fails (an arena with no parts, or nothing
    // walkable, included) or there are more than maxNodes nodes. Nodes are numbered as Detour numbers its polygons.
    NavGraph(const sim::ArenaDef& arena, const sim::HandlingDef& handling, const NavConfig& config = {});
    ~NavGraph();
    NavGraph(const NavGraph&) = delete;
    NavGraph& operator=(const NavGraph&) = delete;

    [[nodiscard]] int nodeCount() const;
    [[nodiscard]] core::Vec3 centroid(uint16_t node) const;
    [[nodiscard]] uint16_t nextHop(uint16_t from, uint16_t to) const; // `to` when equal; kNoNode when unreachable
    [[nodiscard]] float distance(uint16_t from, uint16_t to) const;   // 0 when equal; +inf when unreachable
    // The midpoint of the edge two neighbours share; centroid(to) when they are not neighbours.
    [[nodiscard]] core::Vec3 portal(uint16_t from, uint16_t to) const;
    // D7's point to point: |p - q| when np == nq, else |p - c(np)| + distance(np, nq) + |c(nq) - q|; +inf when
    // unreachable or either node is kNoNode.
    [[nodiscard]] float pathDistance(core::Vec3 p, uint16_t np, core::Vec3 q, uint16_t nq) const;
    [[nodiscard]] const NavBuildStats& stats() const;
    [[nodiscard]] uint64_t digest() const; // FNV-1a over centroids, adjacency and both tables
    // M6 FX1: the ground map, built only for an arena with hazard boxes (Proving Grounds has none, and keeps M4's
    // driving). A column of the arena's 2D grid is lethal when nothing solid in it stands clear of every hazard box (a
    // kart there falls into the void or the lava). lethalDistance: the planar distance from p to the nearest lethal
    // column, to 0.1 m, capped at 25 m; 0 outside the arena's bounds, and +inf with no map. groundTop: the top of the
    // highest solid thing in p's column (a deck, a rail, a block); -inf with none, outside the bounds or with no map.
    [[nodiscard]] bool hasGround() const;
    [[nodiscard]] float lethalDistance(core::Vec3 p) const;
    [[nodiscard]] float groundTop(core::Vec3 p) const;

  private:
    friend class NavQuery;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// One per bot, used by one thread (Detour's query object is not thread-safe; D14's threading). The queries run in
// the caller's floating-point state: think holds core::ScopedSimFpState. "Within 2 m vertically" holds for all four.
class NavQuery {
  public:
    explicit NavQuery(std::shared_ptr<const NavGraph> graph);
    ~NavQuery();

    [[nodiscard]] const NavGraph& graph() const;
    [[nodiscard]] uint16_t nodeAt(core::Vec3 p); // the polygon under p (within 2 m vertically)
    [[nodiscard]] uint16_t nearestNode(core::Vec3 p, float radius, core::Vec3* onMesh = nullptr); // horizontal radius
    // Both ends snapped within kSnapRadius; Detour's raycast (2D) reaches b and ends on b's own polygon, so a line from
    // the floor to the bridge deck above it is not clear.
    [[nodiscard]] bool clearLine(core::Vec3 a, core::Vec3 b);
    // To the nearest mesh edge, capped; 0 off the mesh. With the graph's ground map, if it has one (M6 FX1).
    [[nodiscard]] EdgeReading edgeDistance(core::Vec3 p, float radius);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace kr::bots
