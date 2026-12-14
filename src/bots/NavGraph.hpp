// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The arena's navigation (M4 D6, D7): a Recast navmesh of the arena's parts, reduced to a graph of its polygons with
// all-pairs next-hop and distance tables, and the per-bot Detour queries on it. Recast and Detour types stay in
// src/bots/*.cpp (pimpl). Task 2 owns this header in wave A: additions only.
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
    float areaCell = 24.0f;      // m: the area-id checkerboard's square (B1); bounds every polygon
    int maxNodes = kMaxNavNodes; // the cap; a test lowers it to prove the throw (review I6)
};

struct NavBuildStats {
    int nodes = 0, triangles = 0, components = 0;
    float largestArea = 0; // m2, the largest polygon's horizontal area
    double buildMs = 0;    // reported only
};

class NavGraph {
  public:
    // Holds core::ScopedSimFpState. Throws std::runtime_error when Recast fails or there are more than maxNodes nodes.
    NavGraph(const sim::ArenaDef& arena, const sim::HandlingDef& handling, const NavConfig& config = {});
    ~NavGraph();
    NavGraph(const NavGraph&) = delete;
    NavGraph& operator=(const NavGraph&) = delete;

    [[nodiscard]] int nodeCount() const;
    [[nodiscard]] core::Vec3 centroid(uint16_t node) const;
    [[nodiscard]] uint16_t nextHop(uint16_t from, uint16_t to) const;  // `to` when equal; kNoNode when unreachable
    [[nodiscard]] float distance(uint16_t from, uint16_t to) const;    // 0 when equal; +inf when unreachable
    [[nodiscard]] core::Vec3 portal(uint16_t from, uint16_t to) const; // the midpoint of the edge two neighbours share
    // D7's point to point: |p - q| when np == nq, else |p - c(np)| + distance(np, nq) + |c(nq) - q|; +inf when
    // unreachable or either node is kNoNode.
    [[nodiscard]] float pathDistance(core::Vec3 p, uint16_t np, core::Vec3 q, uint16_t nq) const;
    [[nodiscard]] const NavBuildStats& stats() const;
    [[nodiscard]] uint64_t digest() const; // FNV-1a over centroids, adjacency and both tables

  private:
    friend class NavQuery;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// One per bot, used by one thread (Detour's query object is not thread-safe; D14's threading).
class NavQuery {
  public:
    explicit NavQuery(std::shared_ptr<const NavGraph> graph);
    ~NavQuery();

    [[nodiscard]] const NavGraph& graph() const;
    [[nodiscard]] uint16_t nodeAt(core::Vec3 p); // the polygon under p (within 2 m vertically)
    [[nodiscard]] uint16_t nearestNode(core::Vec3 p, float radius, core::Vec3* onMesh = nullptr); // horizontal radius
    [[nodiscard]] bool clearLine(core::Vec3 a, core::Vec3 b);     // both snapped within kSnapRadius; Detour raycast
    [[nodiscard]] float edgeDistance(core::Vec3 p, float radius); // to the nearest mesh edge, capped; 0 off the mesh

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace kr::bots
