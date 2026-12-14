// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The arena's navigation (M4 D6, D7). The arena's parts become a triangle soup, Recast turns it into a navmesh eroded
// by the chassis radius plus the cross-track error and cut into polygons no larger than one area cell (review B1),
// Detour holds it, and Dijkstra from every polygon gives the next-hop and distance tables. Recast and Detour types stay
// in this file.
#include "bots/NavGraph.hpp"

#include "core/DetMath.hpp"
#include "core/FpEnv.hpp"
#include "core/Hash.hpp"
#include "core/MathUtil.hpp"

#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>
#include <DetourNavMeshQuery.h>
#include <Recast.h>
#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <functional>
#include <limits>
#include <queue>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace kr::bots {

namespace {

using core::Vec3;

constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kVerticalReach = 2.0f; // m: how far above or below a point its polygon may be
constexpr float kNudge = 0.01f;        // m: how far clearLine moves its ends into their polygons

// The arena's surfaces as Recast takes them: three floats per vertex, three indices per triangle.
struct Soup {
    std::vector<float> verts;
    std::vector<int> tris;

    void tri(Vec3 a, Vec3 b, Vec3 c)
    {
        for (const Vec3 v : {a, b, c}) {
            tris.push_back(static_cast<int>(verts.size() / 3));
            verts.insert(verts.end(), {v.x, v.y, v.z});
        }
    }
    // Two triangles, wound so that Recast's normal, (b - a) x (c - a), points along `facing`: only a face that looks
    // up can be walkable.
    void quad(Vec3 facing, Vec3 a, Vec3 b, Vec3 c, Vec3 d)
    {
        if (core::dot(core::cross(b - a, c - a), facing) < 0.0f) {
            std::swap(b, d);
        }
        tri(a, b, c);
        tri(a, c, d);
    }

    // D6: a grid with no holes is its corners' quad (its jitter moves vertices only within its plane, its noise by
    // 1.5 cm); a grid with holes is one quad per open cell, open as PhysicsWorld leaves it.
    void add(const sim::Grid& g)
    {
        const auto at = [&g](int i, int j) {
            return g.origin + g.du * static_cast<float>(i) + g.dv * static_cast<float>(j);
        };
        if (g.holes.empty()) {
            quad(g.normal, at(0, 0), at(g.nu, 0), at(g.nu, g.nv), at(0, g.nv));
            return;
        }
        for (int j = 0; j < g.nv; ++j) {
            for (int i = 0; i < g.nu; ++i) {
                const Vec3 c = at(i, j) + (g.du + g.dv) * 0.5f;
                const bool hole = std::ranges::any_of(
                    g.holes, [c](const sim::Rect& r) { return c.x > r.x0 && c.x < r.x1 && c.z > r.z0 && c.z < r.z1; });
                if (!hole) {
                    quad(g.normal, at(i, j), at(i + 1, j), at(i + 1, j + 1), at(i, j + 1));
                }
            }
        }
    }
    void add(const sim::MeshPart& m)
    {
        for (const sim::Grid& g : m.grids) {
            add(g);
        }
    }
    void add(const sim::BoxPart& b)
    {
        const Vec3 lo = b.center - b.halfExtents, hi = b.center + b.halfExtents;
        const auto p = [&](bool x, bool y, bool z) { return Vec3{x ? hi.x : lo.x, y ? hi.y : lo.y, z ? hi.z : lo.z}; };
        quad({0, 1, 0}, p(0, 1, 0), p(1, 1, 0), p(1, 1, 1), p(0, 1, 1));
        quad({0, -1, 0}, p(0, 0, 0), p(1, 0, 0), p(1, 0, 1), p(0, 0, 1));
        quad({0, 0, -1}, p(0, 0, 0), p(1, 0, 0), p(1, 1, 0), p(0, 1, 0));
        quad({0, 0, 1}, p(0, 0, 1), p(1, 0, 1), p(1, 1, 1), p(0, 1, 1));
        quad({-1, 0, 0}, p(0, 0, 0), p(0, 0, 1), p(0, 1, 1), p(0, 1, 0));
        quad({1, 0, 0}, p(1, 0, 0), p(1, 0, 1), p(1, 1, 1), p(1, 1, 0));
    }
    // S1's ramp, rising along +x to a vertical lip; its height from det::sinCos, as PhysicsWorld's.
    void add(const sim::WedgePart& w)
    {
        float s = 0.0f;
        float c = 1.0f;
        core::det::sinCos(w.angleDeg * (core::kPi / 180.0f), s, c);
        const float h = w.length * s / c, l = w.length, hw = w.halfWidth;
        const auto p = [&w](float x, float y, float z) { return w.origin + Vec3{x, y, z}; };
        quad({-h, l, 0}, p(0, 0, -hw), p(0, 0, hw), p(l, h, hw), p(l, h, -hw));
        quad({1, 0, 0}, p(l, 0, -hw), p(l, h, -hw), p(l, h, hw), p(l, 0, hw));
        tri(p(0, 0, -hw), p(l, 0, -hw), p(l, h, -hw));
        tri(p(0, 0, hw), p(l, h, hw), p(l, 0, hw));
    }
};

template <typename T> using Owned = std::unique_ptr<T, void (*)(T*)>;

void require(bool ok, const char* step)
{
    if (!ok) {
        throw std::runtime_error(std::string("NavGraph: Recast failed at ") + step);
    }
}

// Recast's poly mesh of the soup, with D6's settings and B1's area cells.
Owned<rcPolyMesh> buildPolyMesh(const Soup& soup, float radius, const NavConfig& c)
{
    const int nv = static_cast<int>(soup.verts.size() / 3), nt = static_cast<int>(soup.tris.size() / 3);
    if (nt == 0) {
        throw std::runtime_error("NavGraph: the arena has no parts");
    }
    rcContext ctx(false);
    rcConfig cfg{};
    cfg.cs = c.cellSize;
    cfg.ch = c.cellHeight;
    cfg.walkableSlopeAngle = c.walkableSlopeDeg;
    cfg.walkableHeight = static_cast<int>(std::ceil(c.walkableHeight / c.cellHeight));
    cfg.walkableClimb = static_cast<int>(std::floor(c.walkableClimb / c.cellHeight));
    cfg.walkableRadius = static_cast<int>(std::ceil(radius / c.cellSize));
    cfg.maxEdgeLen = static_cast<int>(c.maxEdgeLen / c.cellSize);
    cfg.maxSimplificationError = c.maxSimplificationError;
    cfg.minRegionArea = c.minRegionSide * c.minRegionSide;
    cfg.mergeRegionArea = c.mergeRegionSide * c.mergeRegionSide;
    cfg.maxVertsPerPoly = c.maxVertsPerPoly;
    rcCalcBounds(soup.verts.data(), nv, cfg.bmin, cfg.bmax);
    rcCalcGridSize(cfg.bmin, cfg.bmax, cfg.cs, &cfg.width, &cfg.height);

    Owned<rcHeightfield> hf{rcAllocHeightfield(), rcFreeHeightField};
    require(hf && rcCreateHeightfield(&ctx, *hf, cfg.width, cfg.height, cfg.bmin, cfg.bmax, cfg.cs, cfg.ch),
            "the heightfield");
    std::vector<unsigned char> areas(static_cast<std::size_t>(nt), RC_NULL_AREA);
    rcMarkWalkableTriangles(&ctx, cfg.walkableSlopeAngle, soup.verts.data(), nv, soup.tris.data(), nt, areas.data());
    require(
        rcRasterizeTriangles(&ctx, soup.verts.data(), nv, soup.tris.data(), areas.data(), nt, *hf, cfg.walkableClimb),
        "rasterising");
    rcFilterLowHangingWalkableObstacles(&ctx, cfg.walkableClimb, *hf);
    rcFilterLedgeSpans(&ctx, cfg.walkableHeight, cfg.walkableClimb, *hf);
    rcFilterWalkableLowHeightSpans(&ctx, cfg.walkableHeight, *hf);

    Owned<rcCompactHeightfield> chf{rcAllocCompactHeightfield(), rcFreeCompactHeightfield};
    require(chf && rcBuildCompactHeightfield(&ctx, cfg.walkableHeight, cfg.walkableClimb, *hf, *chf),
            "the compact heightfield");
    hf.reset();
    require(rcErodeWalkableArea(&ctx, cfg.walkableRadius, *chf), "the erosion");
    // B1: a 4-colour checkerboard of area ids, so that no region, and so no polygon, spans two cells. Every cell's
    // eight neighbours have other ids. Adjacency across the cells is unchanged.
    for (int j = 0; c.areaCell > 0.0f && cfg.bmin[2] + static_cast<float>(j) * c.areaCell < cfg.bmax[2]; ++j) {
        for (int i = 0; cfg.bmin[0] + static_cast<float>(i) * c.areaCell < cfg.bmax[0]; ++i) {
            const float lo[3] = {cfg.bmin[0] + static_cast<float>(i) * c.areaCell, cfg.bmin[1] - 1.0f,
                                 cfg.bmin[2] + static_cast<float>(j) * c.areaCell};
            const float hi[3] = {lo[0] + c.areaCell, chf->bmax[1] + 1.0f, lo[2] + c.areaCell};
            rcMarkBoxArea(&ctx, lo, hi, static_cast<unsigned char>(1 + ((i + j) & 1) + 2 * (j & 1)), *chf);
        }
    }
    require(rcBuildDistanceField(&ctx, *chf), "the distance field");
    require(rcBuildRegions(&ctx, *chf, 0, cfg.minRegionArea, cfg.mergeRegionArea), "the regions");
    Owned<rcContourSet> contours{rcAllocContourSet(), rcFreeContourSet};
    require(contours && rcBuildContours(&ctx, *chf, cfg.maxSimplificationError, cfg.maxEdgeLen, *contours),
            "the contours");
    Owned<rcPolyMesh> mesh{rcAllocPolyMesh(), rcFreePolyMesh};
    require(mesh && rcBuildPolyMesh(&ctx, *contours, cfg.maxVertsPerPoly, *mesh), "the poly mesh");
    return mesh;
}

// Detour's single-tile navmesh of the poly mesh, with no detail mesh (Detour accepts none).
Owned<dtNavMesh> buildNavMesh(rcPolyMesh& pm, float radius, const NavConfig& c)
{
    std::fill_n(pm.flags, pm.npolys, static_cast<unsigned short>(1)); // the default dtQueryFilter passes flag 1
    dtNavMeshCreateParams p{};
    p.verts = pm.verts;
    p.vertCount = pm.nverts;
    p.polys = pm.polys;
    p.polyAreas = pm.areas;
    p.polyFlags = pm.flags;
    p.polyCount = pm.npolys;
    p.nvp = pm.nvp;
    p.walkableHeight = c.walkableHeight;
    p.walkableRadius = radius;
    p.walkableClimb = c.walkableClimb;
    rcVcopy(p.bmin, pm.bmin);
    rcVcopy(p.bmax, pm.bmax);
    p.cs = pm.cs;
    p.ch = pm.ch;
    p.buildBvTree = true;
    unsigned char* data = nullptr;
    int size = 0;
    require(dtCreateNavMeshData(&p, &data, &size), "dtCreateNavMeshData");
    Owned<dtNavMesh> nav{dtAllocNavMesh(), dtFreeNavMesh};
    if (!nav || dtStatusFailed(nav->init(data, size, DT_TILE_FREE_DATA))) {
        dtFree(data);
        require(false, "dtNavMesh::init");
    }
    return nav;
}

Vec3 vec(const float* v)
{
    return {v[0], v[1], v[2]};
}

float planarDistance(Vec3 a, Vec3 b)
{
    return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.z - b.z) * (a.z - b.z));
}

} // namespace

struct NavGraph::Impl {
    struct Edge {
        uint16_t to;
        Vec3 portal; // the shared edge's midpoint
        float weight;
    };
    Owned<dtNavMesh> mesh{nullptr, dtFreeNavMesh};
    int n = 0;
    std::vector<Vec3> centroids;
    std::vector<std::vector<Edge>> edges;
    std::vector<uint16_t> next; // [from * n + to]
    std::vector<float> dist;    // [from * n + to]
    NavBuildStats stats;
};

NavGraph::NavGraph(const sim::ArenaDef& arena, const sim::HandlingDef& handling, const NavConfig& config)
    : impl_(std::make_unique<Impl>())
{
    const core::ScopedSimFpState fp;
    const auto t0 = std::chrono::steady_clock::now();
    Impl& g = *impl_;

    Soup soup;
    for (const sim::ArenaPart& part : arena.parts) {
        std::visit([&soup](const auto& p) { soup.add(p); }, part);
    }
    const float radius = handling.chassisRadius + config.crossTrack;
    Owned<rcPolyMesh> pm = buildPolyMesh(soup, radius, config);
    if (pm->npolys > config.maxNodes || pm->npolys >= kNoNode) {
        throw std::runtime_error("NavGraph: " + std::to_string(pm->npolys) +
                                 " polygons, more than NavConfig::maxNodes (" + std::to_string(config.maxNodes) +
                                 "); the arena needs a coarser NavConfig");
    }
    g.mesh = buildNavMesh(*pm, radius, config);
    pm.reset();

    // The graph: a node per polygon, an edge per shared polygon edge (a single tile's links span whole edges).
    const dtNavMesh& mesh = *g.mesh;
    const dtMeshTile* tile = mesh.getTile(0);
    g.n = tile->header->polyCount;
    const auto n = static_cast<std::size_t>(g.n);
    g.centroids.resize(n);
    g.edges.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        const dtPoly& poly = tile->polys[i];
        const auto corner = [&](unsigned k) { return vec(&tile->verts[poly.verts[k % poly.vertCount] * 3]); };
        Vec3 sum{};
        float area2 = 0.0f;
        for (unsigned k = 0; k < poly.vertCount; ++k) {
            const Vec3 a = corner(k), b = corner(k + 1);
            sum += a;
            area2 += a.x * b.z - b.x * a.z;
        }
        g.centroids[i] = sum / static_cast<float>(poly.vertCount);
        g.stats.largestArea = std::max(g.stats.largestArea, 0.5f * std::fabs(area2));
    }
    for (std::size_t i = 0; i < n; ++i) {
        const dtPoly& poly = tile->polys[i];
        for (unsigned k = poly.firstLink; k != DT_NULL_LINK; k = tile->links[k].next) {
            const dtLink& link = tile->links[k];
            const auto j = static_cast<uint16_t>(mesh.decodePolyIdPoly(link.ref));
            const Vec3 a = vec(&tile->verts[poly.verts[link.edge] * 3]);
            const Vec3 b = vec(&tile->verts[poly.verts[(link.edge + 1) % poly.vertCount] * 3]);
            const Vec3 m = (a + b) * 0.5f;
            // The same two terms from either side, so an edge weighs the same both ways, to the bit.
            const float w = core::length(m - g.centroids[i]) + core::length(g.centroids[j] - m);
            g.edges[i].push_back({j, m, w});
        }
    }

    // Dijkstra towards every node t, over the symmetric weights: each node's parent is its next hop to t, so following
    // next hops stays in one shortest-path tree. Ties go to the lower node index (the heap's order).
    g.next.assign(n * n, kNoNode);
    g.dist.assign(n * n, kInf);
    using Item = std::pair<float, uint16_t>;
    for (std::size_t t = 0; t < n; ++t) {
        const auto at = [&](std::size_t u) { return u * n + t; };
        g.dist[at(t)] = 0.0f;
        g.next[at(t)] = static_cast<uint16_t>(t);
        std::priority_queue<Item, std::vector<Item>, std::greater<>> open;
        open.emplace(0.0f, static_cast<uint16_t>(t));
        while (!open.empty()) {
            const auto [d, u] = open.top();
            open.pop();
            if (d > g.dist[at(u)]) {
                continue;
            }
            for (const Impl::Edge& e : g.edges[u]) {
                const float through = d + e.weight;
                if (through < g.dist[at(e.to)]) {
                    g.dist[at(e.to)] = through;
                    g.next[at(e.to)] = u;
                    open.emplace(through, e.to);
                }
            }
        }
    }

    g.stats.nodes = g.n;
    g.stats.triangles = static_cast<int>(soup.tris.size() / 3);
    for (std::size_t i = 0; i < n; ++i) { // a component's first node reaches no lower one
        g.stats.components +=
            std::none_of(g.dist.begin() + static_cast<std::ptrdiff_t>(i * n),
                         g.dist.begin() + static_cast<std::ptrdiff_t>(i * n + i), [](float d) { return d < kInf; });
    }
    g.stats.buildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

NavGraph::~NavGraph() = default;

int NavGraph::nodeCount() const
{
    return impl_->n;
}

core::Vec3 NavGraph::centroid(uint16_t node) const
{
    return impl_->centroids.at(node);
}

uint16_t NavGraph::nextHop(uint16_t from, uint16_t to) const
{
    return from < impl_->n && to < impl_->n ? impl_->next[from * static_cast<std::size_t>(impl_->n) + to] : kNoNode;
}

float NavGraph::distance(uint16_t from, uint16_t to) const
{
    return from < impl_->n && to < impl_->n ? impl_->dist[from * static_cast<std::size_t>(impl_->n) + to] : kInf;
}

core::Vec3 NavGraph::portal(uint16_t from, uint16_t to) const
{
    for (const Impl::Edge& e : impl_->edges.at(from)) {
        if (e.to == to) {
            return e.portal;
        }
    }
    return centroid(to);
}

float NavGraph::pathDistance(core::Vec3 p, uint16_t np, core::Vec3 q, uint16_t nq) const
{
    if (np == kNoNode || nq == kNoNode) {
        return kInf;
    }
    if (np == nq) {
        return core::length(q - p);
    }
    const float d = distance(np, nq);
    return d < kInf ? core::length(centroid(np) - p) + d + core::length(q - centroid(nq)) : kInf;
}

const NavBuildStats& NavGraph::stats() const
{
    return impl_->stats;
}

uint64_t NavGraph::digest() const
{
    const Impl& g = *impl_;
    uint64_t h = core::kFnvOffset;
    const auto add = [&h](auto value) { h = core::fnv1a64(std::as_bytes(std::span{&value, 1}), h); };
    for (const Vec3 c : g.centroids) {
        add(c.x);
        add(c.y);
        add(c.z);
    }
    for (const std::vector<Impl::Edge>& edges : g.edges) {
        add(static_cast<uint16_t>(edges.size()));
        for (const Impl::Edge& e : edges) {
            add(e.to);
        }
    }
    h = core::fnv1a64(std::as_bytes(std::span{g.next}), h);
    return core::fnv1a64(std::as_bytes(std::span{g.dist}), h);
}

struct NavQuery::Impl {
    std::shared_ptr<const NavGraph> graph;
    const dtNavMesh* mesh = nullptr;
    Owned<dtNavMeshQuery> query{dtAllocNavMeshQuery(), dtFreeNavMeshQuery};
    dtQueryFilter filter;        // every area (B1's ids) and flag 1 pass
    std::vector<dtPolyRef> path; // the polygons a raycast crosses: each at most once

    // The polygon nearest p within the box of half extents (reach, kVerticalReach, reach), and the nearest point on it.
    dtPolyRef nearest(Vec3 p, float reach, Vec3& on, bool& over) const
    {
        const float c[3] = {p.x, p.y, p.z}, extents[3] = {reach, kVerticalReach, reach};
        float pt[3] = {p.x, p.y, p.z};
        dtPolyRef ref = 0;
        over = false;
        if (dtStatusFailed(query->findNearestPoly(c, extents, &filter, &ref, pt, &over))) {
            return 0;
        }
        on = vec(pt);
        return ref;
    }
    // The polygon under p, or 0.
    dtPolyRef under(Vec3 p, Vec3& on) const
    {
        bool over = false;
        const dtPolyRef ref = nearest(p, 0.05f, on, over);
        return over ? ref : 0;
    }
    // nearestNode's snap: the nearest polygon within `radius` horizontally, or 0.
    dtPolyRef snap(Vec3 p, float radius, Vec3& on) const
    {
        bool over = false;
        const dtPolyRef ref = nearest(p, radius, on, over);
        return ref != 0 && planarDistance(on, p) <= radius ? ref : 0;
    }
    uint16_t index(dtPolyRef ref) const
    {
        return ref != 0 ? static_cast<uint16_t>(mesh->decodePolyIdPoly(ref)) : kNoNode;
    }
};

NavQuery::NavQuery(std::shared_ptr<const NavGraph> graph) : impl_(std::make_unique<Impl>())
{
    if (!graph) {
        throw std::invalid_argument("NavQuery: no graph");
    }
    Impl& q = *impl_;
    q.mesh = graph->impl_->mesh.get();
    q.path.resize(static_cast<std::size_t>(graph->nodeCount()));
    // The node pool serves findDistanceToWall's search; one node per polygon covers any radius.
    if (!q.query || dtStatusFailed(q.query->init(q.mesh, std::max(graph->nodeCount(), 16)))) {
        throw std::runtime_error("NavQuery: dtNavMeshQuery::init failed");
    }
    q.graph = std::move(graph);
}

NavQuery::~NavQuery() = default;

const NavGraph& NavQuery::graph() const
{
    return *impl_->graph;
}

uint16_t NavQuery::nodeAt(core::Vec3 p)
{
    Vec3 on;
    return impl_->index(impl_->under(p, on));
}

uint16_t NavQuery::nearestNode(core::Vec3 p, float radius, core::Vec3* onMesh)
{
    Vec3 on;
    const dtPolyRef ref = impl_->snap(p, radius, on);
    if (ref != 0 && onMesh != nullptr) {
        *onMesh = on;
    }
    return impl_->index(ref);
}

bool NavQuery::clearLine(core::Vec3 a, core::Vec3 b)
{
    Impl& q = *impl_;
    Vec3 from;
    Vec3 to;
    const dtPolyRef start = q.snap(a, kSnapRadius, from), end = q.snap(b, kSnapRadius, to);
    if (start == 0 || end == 0) {
        return false;
    }
    // A snapped point, or a portal, can lie on an edge two polygons share, and Detour's raycast then starts or ends on
    // either side of it by rounding. 1 cm towards its own polygon's centroid puts it strictly inside (they are convex).
    const auto inside = [&q](dtPolyRef ref, Vec3 p) {
        const Vec3 towards = q.graph->centroid(q.index(ref)) - p;
        const float length = core::length(towards);
        return length > kNudge ? p + towards * (kNudge / length) : p;
    };
    from = inside(start, from);
    to = inside(end, to);
    const float s[3] = {from.x, from.y, from.z}, e[3] = {to.x, to.y, to.z};
    float t = 0.0f;
    float normal[3];
    int count = 0;
    const dtStatus status =
        q.query->raycast(start, s, e, &q.filter, &t, normal, q.path.data(), &count, static_cast<int>(q.path.size()));
    // Detour's raycast is 2D: it must also end on b's own polygon, not on one above or below it (the bridge).
    return dtStatusSucceed(status) && t == FLT_MAX && count > 0 && q.path[static_cast<std::size_t>(count - 1)] == end;
}

float NavQuery::edgeDistance(core::Vec3 p, float radius)
{
    Impl& q = *impl_;
    Vec3 on;
    const dtPolyRef ref = q.under(p, on);
    if (ref == 0) {
        return 0.0f;
    }
    const float c[3] = {on.x, on.y, on.z};
    float d = 0.0f;
    float hit[3];
    float normal[3];
    return dtStatusSucceed(q.query->findDistanceToWall(ref, c, radius, &q.filter, &d, hit, normal)) ? d : 0.0f;
}

} // namespace kr::bots
