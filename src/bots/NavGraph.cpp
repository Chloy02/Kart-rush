// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The arena's navigation (M4 D6, D7). The arena's parts become a triangle soup, Recast turns it into a navmesh eroded
// by the chassis radius plus the cross-track error and cut into polygons no larger than one area cell (review B1), with
// the arena's hazard, pad and teleporter boxes cut out (M6 D11), Detour holds it, and Dijkstra from every polygon gives
// the next-hop and distance tables. Recast and Detour types stay in this file.
#include "bots/NavGraph.hpp"

#include "core/DetMath.hpp"
#include "core/FpEnv.hpp"
#include "core/Hash.hpp"
#include "core/MathUtil.hpp"
#include "sim/kart/KartState.hpp"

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

// An axis-aligned box of floor: Recast marks the spans whose floor lies within it.
struct FloorBox {
    Vec3 min, max;
};

// M6 D11: the floor under every hazard, pad and teleporter box, so that no polygon lies where a kart's centre, at ride
// height over the floor, would be in one. Bots use neither pads nor teleporters (off-mesh links are v1.1), so all three
// are holes. Each grows sideways by the erosion radius, as the erosion grows every other edge, and downwards by the
// ride height; never upwards, so Lava Isle's floor, 1.5 m over its lava's top, stays walkable.
std::vector<FloorBox> featureHoles(const sim::ArenaFeatures& f, float radius, float ride)
{
    std::vector<FloorBox> holes;
    const auto add = [&](Vec3 min, Vec3 max) {
        holes.push_back({min - Vec3{radius, ride, radius}, max + Vec3{radius, 0.0f, radius}});
    };
    for (const sim::HazardBox& b : f.hazards) {
        add(b.min, b.max);
    }
    for (const sim::JumpPad& b : f.pads) {
        add(b.min, b.max);
    }
    for (const sim::Teleporter& b : f.teleporters) {
        add(b.min, b.max);
    }
    return holes;
}

// M6 FX1's ground map: the heightfield's columns with a ring of lethal ones round them (outside the bounds there is no
// floor), each holding its distance to the nearest lethal column in decimetres, capped at 255.
struct Ground {
    float x0 = 0, z0 = 0, cs = 1; // the first column's corner (the ring's) and the column size
    int w = 0, h = 0;
    std::vector<uint8_t> dm;
    std::vector<float> top; // the highest span's top; -inf with none
};

// A column is lethal when none of its spans tops out where a kart standing on it (centre at top + ride) is clear of
// every hazard box. Then two chamfer passes (steps of cs and cs x sqrt 2) give each column its distance, over the
// ground a kart drives: from a lethal column, or between two whose tops differ by at most kWallStep. A rail or a wall
// in between is not crossed, so a railed bridge over the void is not near it.
constexpr float kWallStep = 0.5f; // m

Ground buildGround(const rcHeightfield& hf, std::span<const sim::HazardBox> hazards, float ride)
{
    Ground g;
    g.cs = hf.cs;
    g.x0 = hf.bmin[0] - hf.cs;
    g.z0 = hf.bmin[2] - hf.cs;
    g.w = hf.width + 2;
    g.h = hf.height + 2;
    const auto cells = static_cast<std::size_t>(g.w) * static_cast<std::size_t>(g.h);
    g.dm.assign(cells, 0);
    std::vector<float>& top = g.top;
    top.assign(cells, -std::numeric_limits<float>::infinity());
    for (int z = 0; z < hf.height; ++z) {
        for (int x = 0; x < hf.width; ++x) {
            const float cx = hf.bmin[0] + (static_cast<float>(x) + 0.5f) * hf.cs;
            const float cz = hf.bmin[2] + (static_cast<float>(z) + 0.5f) * hf.cs;
            const auto i = static_cast<std::size_t>((z + 1) * g.w + x + 1);
            for (const rcSpan* s = hf.spans[x + z * hf.width]; s != nullptr; s = s->next) {
                top[i] = hf.bmin[1] + static_cast<float>(s->smax) * hf.ch;
                const float y = top[i] + ride;
                const bool safe = std::none_of(hazards.begin(), hazards.end(), [&](const sim::HazardBox& b) {
                    return cx >= b.min.x && cx <= b.max.x && cz >= b.min.z && cz <= b.max.z && y >= b.min.y &&
                           y <= b.max.y;
                });
                g.dm[i] = safe ? uint8_t{255} : g.dm[i];
            }
        }
    }
    const int ortho = static_cast<int>(hf.cs * 10.0f + 0.5f), diag = static_cast<int>(hf.cs * 14.142136f + 0.5f);
    const auto at = [&g](int x, int z) -> uint8_t& { return g.dm[static_cast<std::size_t>(z * g.w + x)]; };
    const auto topAt = [&](int x, int z) { return top[static_cast<std::size_t>(z * g.w + x)]; };
    const auto relax = [&](int x, int z, int nx, int nz, int step) {
        if (nx >= 0 && nx < g.w && nz >= 0 && nz < g.h &&
            (at(nx, nz) == 0 || std::fabs(topAt(nx, nz) - topAt(x, z)) <= kWallStep)) {
            at(x, z) = static_cast<uint8_t>(std::min<int>(at(x, z), at(nx, nz) + step));
        }
    };
    for (int z = 0; z < g.h; ++z) {
        for (int x = 0; x < g.w; ++x) {
            relax(x, z, x - 1, z, ortho);
            relax(x, z, x - 1, z - 1, diag);
            relax(x, z, x, z - 1, ortho);
            relax(x, z, x + 1, z - 1, diag);
        }
    }
    for (int z = g.h - 1; z >= 0; --z) {
        for (int x = g.w - 1; x >= 0; --x) {
            relax(x, z, x + 1, z, ortho);
            relax(x, z, x + 1, z + 1, diag);
            relax(x, z, x, z + 1, ortho);
            relax(x, z, x - 1, z + 1, diag);
        }
    }
    return g;
}

template <typename T> using Owned = std::unique_ptr<T, void (*)(T*)>;

void require(bool ok, const char* step)
{
    if (!ok) {
        throw std::runtime_error(std::string("NavGraph: Recast failed at ") + step);
    }
}

// Recast's poly mesh of the soup, with D6's settings, B1's area cells and D11's holes; and, for an arena that opts in
// to arena driving (v1.2; before, one with hazard boxes), FX1's ground map of the heightfield.
Owned<rcPolyMesh> buildPolyMesh(const Soup& soup, float radius, const NavConfig& c, std::span<const FloorBox> holes,
                                std::span<const sim::HazardBox> hazards, bool withGround, float ride, Ground& ground)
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
    if (withGround) {
        ground = buildGround(*hf, hazards, ride);
    }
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
    // D11's holes (ADR-006 nav 2). rcMarkBoxArea never repaints a null span, so they could as well come first.
    for (const FloorBox& b : holes) {
        const float lo[3] = {b.min.x, b.min.y, b.min.z}, hi[3] = {b.max.x, b.max.y, b.max.z};
        rcMarkBoxArea(&ctx, lo, hi, RC_NULL_AREA, *chf);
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
    Ground ground; // empty unless the arena opts in to arena driving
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
    const float ride = sim::rideHeight(handling);
    Owned<rcPolyMesh> pm = buildPolyMesh(soup, radius, config, featureHoles(arena.features, radius, ride),
                                         arena.features.hazards, arena.arenaDriving, ride, g.ground);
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

int NavGraph::degree(uint16_t node) const
{
    return static_cast<int>(impl_->edges.at(node).size());
}

uint16_t NavGraph::neighbour(uint16_t node, int i) const
{
    return impl_->edges.at(node).at(static_cast<std::size_t>(i)).to;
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

bool NavGraph::hasGround() const
{
    return !impl_->ground.dm.empty();
}

namespace {

// The ground map's column under p, or -1 outside it.
std::ptrdiff_t column(const Ground& g, Vec3 p)
{
    const float fx = (p.x - g.x0) / g.cs, fz = (p.z - g.z0) / g.cs;
    if (!(fx >= 0.0f && fz >= 0.0f && fx < static_cast<float>(g.w) && fz < static_cast<float>(g.h))) {
        return -1;
    }
    return static_cast<std::ptrdiff_t>(static_cast<int>(fz) * g.w + static_cast<int>(fx));
}

} // namespace

float NavGraph::lethalDistance(core::Vec3 p) const
{
    const Ground& g = impl_->ground;
    if (g.dm.empty()) {
        return kInf;
    }
    // Bilinear between the four column centres round p, so that the distance runs smoothly as p moves.
    const float fx = (p.x - g.x0) / g.cs - 0.5f, fz = (p.z - g.z0) / g.cs - 0.5f;
    if (!(fx >= 0.0f && fz >= 0.0f && fx < static_cast<float>(g.w - 1) && fz < static_cast<float>(g.h - 1))) {
        return 0.0f;
    }
    const int x = static_cast<int>(fx), z = static_cast<int>(fz);
    const float u = fx - static_cast<float>(x), w = fz - static_cast<float>(z);
    const auto at = [&g](int cx, int cz) { return static_cast<float>(g.dm[static_cast<std::size_t>(cz * g.w + cx)]); };
    const float near = at(x, z) + u * (at(x + 1, z) - at(x, z));
    const float far = at(x, z + 1) + u * (at(x + 1, z + 1) - at(x, z + 1));
    return 0.1f * (near + w * (far - near));
}

float NavGraph::groundTop(core::Vec3 p) const
{
    const Ground& g = impl_->ground;
    const std::ptrdiff_t i = g.dm.empty() ? -1 : column(g, p);
    return i < 0 ? -kInf : g.top[static_cast<std::size_t>(i)];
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
