// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The arena's navigation (M4 Task 2; D6, D7): Proving Grounds through Recast to a graph of Detour polygons, bounded by
// the 24 m area cells (review B1), with all-pairs next-hop and distance tables and the per-bot queries. Its walls,
// ledge and bridge are the cases the bots must route around. This file is also Recast's and Detour's link proof.
// M6 Task 9 (D11) adds Lava Isle and Sky Docks, whose hazard, pad and teleporter boxes are holes in the mesh.
#include "bots/NavGraph.hpp"

#include "bots/BotFactory.hpp"
#include "bots/BotRig.hpp"
#include "core/FpEnv.hpp"
#include "core/Vec3.hpp"
#include "sim/SimHarness.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/Arenas.hpp"
#include "sim/world/ProvingGrounds.hpp"
#include "support/MathTestSupport.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <doctest/doctest.h>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace kr;
using namespace kr::bots;
using core::Vec3;

namespace {

const sim::ArenaDef& arena()
{
    static const sim::ArenaDef a = sim::provingGrounds();
    return a;
}

// The process's one build, which the rig and every factory share.
const NavGraph& nav()
{
    static const std::shared_ptr<const NavGraph> g = test::provingGroundsNav();
    return *g;
}

float planar(Vec3 a, Vec3 b)
{
    return std::hypot(a.x - b.x, a.z - b.z);
}

constexpr Vec3 kOpen = sim::proving::kOpenSiteCentre; // (-120, 0, 0)

// D7's edge weight: centroid, portal midpoint, centroid.
float hopWeight(const NavGraph& g, uint16_t u, uint16_t v)
{
    const Vec3 m = g.portal(u, v);
    return core::length(m - g.centroid(u)) + core::length(g.centroid(v) - m);
}

// Follows nextHop from `from` to `to`: the sum of the hops' weights, or -1 if it does not arrive within nodeCount hops.
float hopSum(const NavGraph& g, uint16_t from, uint16_t to)
{
    float sum = 0.0f;
    uint16_t u = from;
    for (int hops = 0; hops <= g.nodeCount(); ++hops) {
        if (u == to) {
            return sum;
        }
        const uint16_t v = g.nextHop(u, to);
        if (v == kNoNode) {
            return -1.0f;
        }
        sum += hopWeight(g, u, v);
        u = v;
    }
    return -1.0f;
}

// The route a bot drives (Task 6): from p through the portals of the next hops, then to q. -1 if it never arrives.
float routeLength(const NavGraph& g, Vec3 p, uint16_t from, Vec3 q, uint16_t to)
{
    float length = 0.0f;
    Vec3 at = p;
    uint16_t u = from;
    for (int hops = 0; u != to; ++hops) {
        const uint16_t v = g.nextHop(u, to);
        if (v == kNoNode || hops > g.nodeCount()) {
            return -1.0f;
        }
        const Vec3 m = g.portal(u, v);
        length += core::length(m - at);
        at = m;
        u = v;
    }
    return length + core::length(q - at);
}

// The points that must be on the mesh: every spawn and every loot point.
std::vector<Vec3> keyPoints(const sim::ArenaDef& a = arena())
{
    std::vector<Vec3> points;
    for (const sim::SpawnPoint& s : a.spawns) {
        points.push_back(s.ground);
    }
    points.insert(points.end(), a.lootPoints.begin(), a.lootPoints.end());
    return points;
}

#ifdef KR_SANITIZE
constexpr bool kSanitized = true;
#else
constexpr bool kSanitized = false;
#endif

// M6's arenas (D11), each with its graph's pinned digest: generated on dev Linux, as Proving Grounds' is; a change to
// NavConfig, the arena or the handling re-pins it, with the reason.
struct NewArena {
    std::string title;
    sim::ArenaDef def;
    uint64_t digest;
};

const std::array<NewArena, 2>& newArenas()
{
    static const std::array<NewArena, 2> arenas{{
        {"Lava Isle", sim::lavaIsle(), 0x8734c5a11754a0fe}, // FX4: the ramps widened from 6 m to 9 m
        {"Sky Docks", sim::skyDocks(), 0xe1e75194266ef86c}, // v1.1 Task 4: the figure-eight (M7: 0xbbf1e235a1846651)
    }};
    return arenas;
}

// The process's one build of the arena's graph: the factory's.
std::shared_ptr<const NavGraph> navOf(const sim::ArenaDef& a)
{
    return sharedNavGraph(a, sim::HandlingDef{});
}

// A hazard, pad or teleporter box, judged as the sim judges a kart's centre: min inclusive, max exclusive.
struct FeatureBox {
    Vec3 min, max;
    [[nodiscard]] bool holds(Vec3 p) const
    {
        return p.x >= min.x && p.x < max.x && p.y >= min.y && p.y < max.y && p.z >= min.z && p.z < max.z;
    }
};

std::vector<FeatureBox> featureBoxes(const sim::ArenaDef& a)
{
    std::vector<FeatureBox> boxes;
    for (const sim::HazardBox& b : a.features.hazards) {
        boxes.push_back({b.min, b.max});
    }
    for (const sim::JumpPad& b : a.features.pads) {
        boxes.push_back({b.min, b.max});
    }
    for (const sim::Teleporter& b : a.features.teleporters) {
        boxes.push_back({b.min, b.max});
    }
    return boxes;
}

// A point anywhere over the arena's floor, from a 32-bit LCG.
struct PointStream {
    uint32_t state;
    float next01()
    {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(state >> 8) * (1.0f / 16777216.0f);
    }
    Vec3 next() { return {-200.0f + 400.0f * next01(), 0.0f, -280.0f + 440.0f * next01()}; }
};

struct Answers {
    std::vector<uint16_t> nodes;
    std::vector<Vec3> snapped;
    std::vector<bool> clear;
    std::vector<float> edges;
    bool operator==(const Answers&) const = default;
};

// 1,000 of each query, on the calling thread with its own NavQuery, as a brain makes them inside think.
Answers askThousand(const std::shared_ptr<const NavGraph>& graph)
{
    const core::ScopedSimFpState fp;
    NavQuery q(graph);
    PointStream points{7};
    Answers a;
    for (int i = 0; i < 1000; ++i) {
        const Vec3 p = points.next();
        const Vec3 b = p + Vec3{60.0f * points.next01() - 30.0f, 0.0f, 60.0f * points.next01() - 30.0f};
        Vec3 on{};
        a.nodes.push_back(q.nodeAt(p));
        a.nodes.push_back(q.nearestNode(p, kSnapRadius, &on));
        a.snapped.push_back(on);
        a.clear.push_back(q.clearLine(p, b));
        a.edges.push_back(q.edgeDistance(p, 3.0f));
    }
    return a;
}

} // namespace

TEST_SUITE("bots/nav-graph") {
TEST_CASE("Proving Grounds becomes a graph of 16 to 512 polygons")
{
    const NavBuildStats& s = nav().stats();
    CHECK(nav().nodeCount() >= 16);
    CHECK(nav().nodeCount() <= kMaxNavNodes);
    CHECK(s.nodes == nav().nodeCount());
    CHECK(s.triangles > 0);
    CHECK(s.components >= 1);
    MESSAGE("nodes ", s.nodes, ", components ", s.components, ", soup triangles ", s.triangles, ", largest polygon ",
            s.largestArea, " m2, build ", s.buildMs, " ms"); // shown with --success
}

TEST_CASE("the area cells bound every polygon, so a loot point is near its node's centroid (review B1)")
{
    const NavConfig defaults;
    CHECK(nav().stats().largestArea > 0.0f);
    CHECK(nav().stats().largestArea <= defaults.areaCell * defaults.areaCell);
    NavQuery q(test::provingGroundsNav());
    float worst = 0.0f;
    for (const Vec3 p : arena().lootPoints) {
        const uint16_t n = q.nodeAt(p);
        REQUIRE(n != kNoNode);
        const float d = core::length(nav().centroid(n) - p);
        CHECK(d <= defaults.areaCell);
        worst = std::max(worst, d);
    }
    MESSAGE("the farthest loot point is ", worst, " m from its node's centroid");
}

TEST_CASE("pathDistance: the straight line in one node, else the legs plus the graph distance; +inf apart")
{
    NavQuery q(test::provingGroundsNav());
    const NavGraph& g = nav();
    const float inf = std::numeric_limits<float>::infinity();

    const Vec3 p = arena().lootPoints[1], q2 = p + Vec3{0.5f, 0.0f, 0.5f};
    const uint16_t n = q.nodeAt(p);
    REQUIRE(n != kNoNode);
    CHECK(g.pathDistance(p, n, q2, n) == core::length(q2 - p));
    CHECK(g.pathDistance(p, n, Vec3{50.0f, 0.0f, 50.0f}, n) == core::length(Vec3{50.0f, 0.0f, 50.0f} - p));

    const std::vector<Vec3>& loot = arena().lootPoints;
    for (std::size_t i = 0; i < loot.size(); ++i) {
        for (std::size_t j = 0; j < loot.size(); ++j) {
            const uint16_t ni = q.nodeAt(loot[i]), nj = q.nodeAt(loot[j]);
            REQUIRE(ni != kNoNode);
            REQUIRE(nj != kNoNode);
            const float d = g.pathDistance(loot[i], ni, loot[j], nj);
            CHECK(d >= core::length(loot[j] - loot[i]) - 1e-3f);
            if (ni != nj) {
                const float legs = core::length(g.centroid(ni) - loot[i]) + g.distance(ni, nj) +
                                   core::length(loot[j] - g.centroid(nj));
                CHECK(d == doctest::Approx(legs).epsilon(1e-6));
            }
        }
    }

    CHECK(g.pathDistance(p, kNoNode, q2, n) == inf);
    CHECK(g.pathDistance(p, n, q2, kNoNode) == inf);
    CHECK(g.distance(kNoNode, n) == inf);
    CHECK(g.nextHop(n, kNoNode) == kNoNode);
    const Vec3 ledgeTop{40.0f, 1.0f, -100.0f};
    const uint16_t top = q.nodeAt(ledgeTop);
    if (top != kNoNode) { // the ledge top is a component of its own
        CHECK(g.pathDistance(kOpen, q.nodeAt(kOpen), ledgeTop, top) == inf);
    }
}

TEST_CASE("every spawn and every loot point is on a node, and all are reachable from each other")
{
    NavQuery q(test::provingGroundsNav());
    const std::vector<Vec3> points = keyPoints();
    std::vector<uint16_t> nodes;
    for (const Vec3 p : points) {
        const uint16_t n = q.nodeAt(p);
        CHECK_MESSAGE(n != kNoNode, "no node at ", p);
        nodes.push_back(n);
    }
    for (const uint16_t a : nodes) {
        for (const uint16_t b : nodes) {
            CHECK(std::isfinite(nav().distance(a, b)));
        }
    }
}

TEST_CASE("routes: nextHop reaches every loot point from every spawn, and the hops' weights sum to the distance")
{
    const NavGraph& g = nav();
    for (uint16_t u = 0; u < g.nodeCount(); ++u) {
        CHECK(g.nextHop(u, u) == u);
        CHECK(g.distance(u, u) == 0.0f);
    }
    NavQuery q(test::provingGroundsNav());
    for (const sim::SpawnPoint& s : arena().spawns) {
        for (const Vec3 loot : arena().lootPoints) {
            const uint16_t from = q.nodeAt(s.ground), to = q.nodeAt(loot);
            REQUIRE(from != kNoNode);
            REQUIRE(to != kNoNode);
            const float sum = hopSum(g, from, to);
            REQUIRE(sum >= 0.0f);
            CHECK(sum == doctest::Approx(g.distance(from, to)).epsilon(1e-3));
        }
    }
}

TEST_CASE("the open floor: a clear line, and a portal route at most 1.3 times the straight line")
{
    NavQuery q(test::provingGroundsNav());
    const Vec3 a = kOpen, b{-120.0f, 0.0f, 50.0f};
    CHECK(q.clearLine(a, b));
    const float route = routeLength(nav(), a, q.nodeAt(a), b, q.nodeAt(b));
    CHECK(route >= 50.0f - 1e-3f);
    CHECK(route <= 1.3f * 50.0f);
    MESSAGE("open floor route ", route, " m for 50 m");
}

TEST_CASE("the long wall blocks the line, and the graph goes around its end")
{
    NavQuery q(test::provingGroundsNav());
    const Vec3 north{60.0f, 0.0f, -150.0f}, south{60.0f, 0.0f, -170.0f};
    CHECK_FALSE(q.clearLine(north, south));
    CHECK_FALSE(q.clearLine(south, north));
    const float d = nav().pathDistance(north, q.nodeAt(north), south, q.nodeAt(south));
    CHECK(std::isfinite(d));
    CHECK(d > 150.0f);
    MESSAGE("around the long wall: ", d, " m");
}

TEST_CASE("the ledge blocks the line, and its top is not reachable from the open site")
{
    NavQuery q(test::provingGroundsNav());
    CHECK(q.clearLine({10.0f, 0.0f, -100.0f}, {10.0f, 0.0f, -130.0f})); // beside it, the floor is open
    CHECK_FALSE(q.clearLine({10.0f, 0.0f, -100.0f}, {70.0f, 0.0f, -100.0f}));
    const uint16_t top = q.nodeAt({40.0f, 1.0f, -100.0f});
    if (top != kNoNode) {
        CHECK(nav().nextHop(q.nodeAt(kOpen), top) == kNoNode);
        CHECK_FALSE(std::isfinite(nav().distance(q.nodeAt(kOpen), top)));
    }
}

TEST_CASE("the bridge: the floor under it is reachable, its deck is not, and no line reaches up to the deck")
{
    NavQuery q(test::provingGroundsNav());
    const uint16_t open = q.nodeAt(kOpen), under = q.nodeAt({60.0f, 0.0f, -40.0f});
    REQUIRE(under != kNoNode);
    CHECK(std::isfinite(nav().distance(open, under)));
    const uint16_t deck = q.nodeAt({60.0f, 3.0f, -40.0f});
    if (deck != kNoNode) {
        CHECK(deck != under);
        CHECK_FALSE(std::isfinite(nav().distance(open, deck)));
        // Detour's raycast is 2D: under the deck it runs on along the floor.
        CHECK(q.clearLine({60.0f, 0.0f, -55.0f}, {60.0f, 0.0f, -40.0f})); // z = -40 is an area cell's edge
        CHECK(q.clearLine({60.0f, 0.0f, -40.0f}, {60.0f, 0.0f, -55.0f}));
        CHECK_FALSE(q.clearLine({60.0f, 0.0f, -55.0f}, {60.0f, 3.0f, -40.0f}));
    }
}

TEST_CASE("erosion: the chassis radius plus 1 m keeps the mesh off the arena's edge and the walls")
{
    NavQuery q(test::provingGroundsNav());
    CHECK(q.nodeAt({-199.5f, 0.0f, 0.0f}) == kNoNode);
    CHECK(q.nodeAt({60.0f, 0.0f, -158.2f}) == kNoNode);
    CHECK(q.nodeAt({-196.0f, 0.0f, 0.0f}) != kNoNode);
    CHECK(q.nodeAt({60.0f, 0.0f, -156.0f}) != kNoNode);
    CHECK(q.edgeDistance(kOpen, 3.0f) == doctest::Approx(3.0f).epsilon(1e-4));
    const float nearWall = q.edgeDistance({60.0f, 0.0f, -156.5f}, 3.0f);
    CHECK(nearWall < 2.0f);
    CHECK(q.edgeDistance({-199.5f, 0.0f, 0.0f}, 3.0f) == 0.0f); // off the mesh
    MESSAGE("edgeDistance 1.5 m from the long wall: ", nearWall);
}

TEST_CASE("clearLine from and to the portals: lines that start or end on a shared edge are clear")
{
    // A route's points are portals, on the edge two polygons share, so the snap and the raycast may each pick either
    // side. A polygon is convex: its centroid sees all of its edges.
    NavQuery q(test::provingGroundsNav());
    const NavGraph& g = nav();
    int lines = 0, clear = 0;
    for (uint16_t u = 0; u < g.nodeCount(); ++u) {
        for (uint16_t v = 0; v < g.nodeCount(); ++v) {
            if (u == v || g.nextHop(u, v) != v) {
                continue; // not neighbours
            }
            const Vec3 m = g.portal(u, v);
            for (const auto& [a, b] : {std::pair{g.centroid(u), m}, std::pair{m, g.centroid(u)},
                                       std::pair{m, g.centroid(v)}, std::pair{g.centroid(v), m}}) {
                const bool ok = q.clearLine(a, b);
                CHECK_MESSAGE(ok, "nodes ", u, " and ", v, ": ", a, " to ", b);
                clear += ok;
                ++lines;
            }
        }
    }
    CHECK(lines > 4 * g.nodeCount());
    MESSAGE(clear, " of ", lines, " lines between centroids and portals are clear");
}

TEST_CASE("clearLine to a kart in the erosion band: it snaps onto the mesh's border and the line is clear")
{
    // A kart's centre comes to within chassisRadius of a wall, inside the band the erosion leaves off the mesh, so
    // Sight's lines often end there. Snapped, the end lies on the border, which must not count as a hit.
    NavQuery q(test::provingGroundsNav());
    int clear = 0, lines = 0;
    for (float t = 0.0f; t < 40.0f; t += 0.37f) {
        clear += q.clearLine({-185.0f, 0.0f, -20.0f + t}, {-199.3f, 0.0f, -25.0f + 1.1f * t});       // the west edge
        clear += q.clearLine({-10.0f + 3.0f * t, 0.0f, -140.0f}, {-5.0f + 3.0f * t, 0.0f, -158.4f}); // the wall
        lines += 2;
    }
    CHECK(clear == lines);
}

TEST_CASE("nearestNode snaps a point in the erosion band onto the mesh, within the snap radius")
{
    NavQuery q(test::provingGroundsNav());
    for (const Vec3 p : {Vec3{-199.5f, 0.0f, 0.0f}, Vec3{60.0f, 0.0f, -158.5f}}) {
        Vec3 on{1e9f, 1e9f, 1e9f};
        const uint16_t n = q.nearestNode(p, kSnapRadius, &on);
        REQUIRE_MESSAGE(n != kNoNode, "no node near ", p);
        CHECK(planar(on, p) <= kSnapRadius);
        CHECK(planar(on, p) > 0.0f);
        CHECK(std::fabs(on.y - p.y) < 2.0f);
    }
    // Beyond the radius there is nothing to snap to.
    CHECK(q.nearestNode({-199.5f, 0.0f, 0.0f}, 0.5f) == kNoNode);
    CHECK(q.nearestNode({0.0f, 0.0f, 400.0f}, kSnapRadius) == kNoNode);
}

TEST_CASE("the build is deterministic, under a hostile MXCSR too, and the digest covers the graph")
{
    const sim::HandlingDef h{};
    const NavGraph again(arena(), h);
    CHECK(again.nodeCount() == nav().nodeCount());
    CHECK(again.digest() == nav().digest());
    const uint64_t hostile =
        test::onThreadWithMxcsr(test::kHostileMxcsr, [&h] { return NavGraph(arena(), h).digest(); });
    CHECK(hostile == nav().digest());
    sim::HandlingDef wider = h;
    wider.chassisRadius = h.chassisRadius + 0.25f; // the contract's second radius: it must build, and differ
    const NavGraph widerGraph(arena(), wider);
    CHECK(widerGraph.nodeCount() > 0);
    CHECK(widerGraph.digest() != nav().digest());
}

TEST_CASE("Proving Grounds' graph has the pinned digest, on every platform kr_tests runs on (M4 FX1)")
{
    // The bot gates' figures agree across dev Linux, the AlmaLinux container and Wine only if Recast builds the same
    // mesh there, and Recast is outside kr_core's -ffp-contract=off and the maths gate. Generated on dev Linux; a
    // change to NavConfig, the arena or the handling re-pins it, with the reason.
    constexpr uint64_t kPinned = 0xa71db7ac3934c067;
    CHECK(nav().digest() == kPinned);
}

TEST_CASE("more polygons than NavConfig::maxNodes throws (review I6), and so does an arena with nothing to stand on")
{
    NavConfig small;
    small.maxNodes = 16;
    const auto t0 = std::chrono::steady_clock::now();
    CHECK_THROWS_WITH_AS(NavGraph(arena(), sim::HandlingDef{}, small), doctest::Contains("maxNodes"),
                         std::runtime_error);
    MESSAGE("the cap threw after ",
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), " ms");
    sim::ArenaDef empty;
    empty.name = "empty";
    CHECK_THROWS_WITH_AS(NavGraph(empty, sim::HandlingDef{}), doctest::Contains("no parts"), std::runtime_error);
}

TEST_CASE("two NavQuerys on one graph, on two threads, give identical answers to 1,000 queries")
{
    const std::shared_ptr<const NavGraph> g = test::provingGroundsNav();
    Answers first, second;
    std::thread a([&] { first = askThousand(g); });
    std::thread b([&] { second = askThousand(g); });
    a.join();
    b.join();
    CHECK(first.nodes.size() == 2000);
    CHECK(first == second);
    // Some of the points are on the mesh, some off it; some lines are clear, some are not.
    CHECK(std::count(first.nodes.begin(), first.nodes.end(), kNoNode) > 0);
    CHECK(std::count(first.nodes.begin(), first.nodes.end(), kNoNode) < 1000);
    CHECK(std::count(first.clear.begin(), first.clear.end(), true) > 0);
    CHECK(std::count(first.clear.begin(), first.clear.end(), false) > 0);
}

TEST_CASE("what a query costs, around the open site where the fights are (reported only)")
{
    const core::ScopedSimFpState fp;
    NavQuery q(test::provingGroundsNav());
    PointStream points{11};
    std::vector<Vec3> a, b;
    for (int i = 0; i < 1000; ++i) {
        a.push_back(kOpen + Vec3{120.0f * points.next01() - 60.0f, 0.0f, 120.0f * points.next01() - 60.0f});
        b.push_back(a.back() + Vec3{60.0f * points.next01() - 30.0f, 0.0f, 60.0f * points.next01() - 30.0f});
    }
    int sink = 0;
    const auto time = [&](auto&& f) {
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 1000; ++i) {
            sink += f(i);
        }
        return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 1000.0;
    };
    const double nearest = time([&](int i) { return static_cast<int>(q.nearestNode(a[i], kSnapRadius)); });
    const double at = time([&](int i) { return static_cast<int>(q.nodeAt(a[i])); });
    const double line = time([&](int i) { return static_cast<int>(q.clearLine(a[i], b[i])); });
    const double edge = time([&](int i) { return static_cast<int>(q.edgeDistance(a[i], 3.0f)); });
    CHECK(sink != 0);
    MESSAGE("us per query: nearestNode ", nearest, ", nodeAt ", at, ", clearLine (<= 42 m) ", line, ", edgeDistance ",
            edge);
}

TEST_CASE("Lava Isle and Sky Docks become graphs within maxNodes, each built in at most 0.6 s at -O2 (M6 D11)")
{
    for (const NewArena& a : newArenas()) {
        const NavBuildStats& s = navOf(a.def)->stats();
        CHECK(s.nodes >= 16);
        CHECK(s.nodes <= kMaxNavNodes);
        if (!kSanitized) {
            CHECK(s.buildMs <= 600.0);
        }
        MESSAGE(a.title, ": nodes ", s.nodes, ", components ", s.components, ", soup triangles ", s.triangles,
                ", largest polygon ", s.largestArea, " m2, build ", s.buildMs, " ms");
    }
}

TEST_CASE("on Lava Isle and Sky Docks every spawn and every loot point snaps to a node, all of one component (D11)")
{
    for (const NewArena& a : newArenas()) {
        const std::shared_ptr<const NavGraph> g = navOf(a.def);
        NavQuery q(g);
        std::vector<uint16_t> nodes;
        for (const Vec3 p : keyPoints(a.def)) {
            const uint16_t n = q.nearestNode(p, kSnapRadius);
            CHECK_MESSAGE(n != kNoNode, a.title, ": no node within the snap radius of ", p);
            if (n != kNoNode) {
                nodes.push_back(n);
            }
        }
        int apart = 0;
        for (const uint16_t u : nodes) {
            for (const uint16_t v : nodes) {
                apart += std::isfinite(g->distance(u, v)) ? 0 : 1;
            }
        }
        CHECK_MESSAGE(apart == 0, a.title, ": ", apart, " pairs of key points cannot reach each other");
    }
}

TEST_CASE("no node of Lava Isle or Sky Docks is in a hazard, pad or teleporter box, at the floor or at a kart's ride "
          "height, and no floor point over a box is on the mesh (D11)")
{
    const float ride = sim::rideHeight(sim::HandlingDef{});
    for (const NewArena& a : newArenas()) {
        const std::shared_ptr<const NavGraph> g = navOf(a.def);
        NavQuery q(g);
        const std::vector<FeatureBox> boxes = featureBoxes(a.def);
        REQUIRE_FALSE(boxes.empty());
        int inside = 0;
        for (uint16_t n = 0; n < g->nodeCount(); ++n) {
            const Vec3 c = g->centroid(n);
            for (const FeatureBox& b : boxes) {
                inside += b.holds(c) || b.holds(c + Vec3{0.0f, ride, 0.0f}) ? 1 : 0;
            }
        }
        CHECK_MESSAGE(inside == 0, a.title, ": ", inside, " node centroids inside a feature box");
        // A 1 m grid over each box's footprint, at its floor (its min y): the pads' and teleporters' deck, the pit's
        // floor. nodeAt looks 2 m up and down.
        int onMesh = 0;
        Vec3 first{};
        for (const FeatureBox& b : boxes) {
            for (float x = b.min.x + 0.25f; x < b.max.x; x += 1.0f) {
                for (float z = b.min.z + 0.25f; z < b.max.z; z += 1.0f) {
                    if (q.nodeAt({x, b.min.y, z}) != kNoNode && onMesh++ == 0) {
                        first = {x, b.min.y, z};
                    }
                }
            }
        }
        CHECK_MESSAGE(onMesh == 0, a.title, ": ", onMesh, " floor points over feature boxes are on the mesh, first ",
                      first);
    }
}

TEST_CASE("Lava Isle's and Sky Docks' graphs have their pinned digests (D11), as Proving Grounds' has")
{
    for (const NewArena& a : newArenas()) {
        const uint64_t d = navOf(a.def)->digest();
        std::array<char, 24> hex{};
        std::snprintf(hex.data(), hex.size(), "0x%016llx", static_cast<unsigned long long>(d));
        CHECK_MESSAGE(d == a.digest, a.title, ": digest ", std::string(hex.data()));
    }
}
// v1.2 Task 2: Lock Yard has no feature boxes, so it stays out of newArenas(), whose feature test needs some.
TEST_CASE("Lock Yard's graph has its pinned digest, within maxNodes, with every spawn and loot point on one component")
{
    const sim::ArenaDef lock = sim::lockYard();
    const std::shared_ptr<const NavGraph> g = navOf(lock);
    std::array<char, 24> hex{};
    std::snprintf(hex.data(), hex.size(), "0x%016llx", static_cast<unsigned long long>(g->digest()));
    CHECK_MESSAGE(g->digest() == 0xebb09f5ceb66a8d4, "Lock Yard: digest ", std::string(hex.data())); // v1.2: new
    const NavBuildStats& s = g->stats();
    CHECK(s.nodes <= kMaxNavNodes);
    if (!kSanitized) {
        CHECK(s.buildMs <= 600.0);
    }
    MESSAGE("Lock Yard: nodes ", s.nodes, ", components ", s.components, ", build ", s.buildMs, " ms");
    NavQuery q(g);
    std::vector<uint16_t> nodes;
    for (const Vec3 p : keyPoints(lock)) {
        const uint16_t n = q.nearestNode(p, kSnapRadius);
        CHECK_MESSAGE(n != kNoNode, "no node within the snap radius of ", p);
        if (n != kNoNode) {
            nodes.push_back(n);
        }
    }
    for (const uint16_t u : nodes) {
        for (const uint16_t v : nodes) {
            CHECK(std::isfinite(g->distance(u, v)));
        }
    }
}
} // TEST_SUITE("bots/nav-graph")
