// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// v1.2 Task 2: Lock Yard (the arena report's P2-1), arena id 3. It passes validateArena; it is an 84 m walled square
// with a 24 m deck at 3 m, four basins at least 14 m wide with a ramp at each end and loot on all three levels; it is
// the same after a quarter turn; nothing in it is lethal and nothing hangs overhead; on a height map of its floor every
// zone has at least 3 ways in or out, no drivable place is narrower than a kart's U-turn (13.2 m) along both axes, and
// every spawn faces 10 m of open floor; its props stand on boxes, clear of spawns and loot; and it stays within the
// body budget.
#include "sim/world/LockYard.hpp"

#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/ArenaFeatures.hpp"
#include "sim/world/Arenas.hpp"
#include "sim/world/PhysicsWorld.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <doctest/doctest.h>
#include <memory>
#include <set>
#include <utility>
#include <variant>
#include <vector>

using namespace kr::sim;
using namespace kr::sim::lock;
using kr::core::Vec3;
using kr::test::KartInputs;

namespace {

constexpr float kCm = 0.01f;
constexpr float kHalfPi = 0.5f * kr::core::kPi;
constexpr float kUTurn = 13.2f; // m: a kart's swept U-turn at 10 m/s, 2R + W (the arena report)
constexpr float kClimb = 0.4f;  // m: a step the navmesh joins across (NavConfig::walkableClimb)

[[nodiscard]] bool near(Vec3 a, Vec3 b)
{
    return kr::core::lengthSq(a - b) <= kCm * kCm;
}

[[nodiscard]] bool sameYaw(float a, float b)
{
    return std::fabs(std::remainder(a - b, 2.0f * kr::core::kPi)) < 1e-3f;
}

// A quarter turn about the centre: north goes to east, east to south.
[[nodiscard]] Vec3 turn(Vec3 v, int quarters = 1)
{
    for (int i = 0; i < quarters; ++i) {
        v = {v.z, v.y, -v.x};
    }
    return v;
}

[[nodiscard]] bool sameSet(const std::vector<Vec3>& a, const std::vector<Vec3>& b)
{
    return a.size() == b.size() &&
           std::ranges::all_of(a, [&b](Vec3 p) { return std::ranges::any_of(b, [p](Vec3 q) { return near(p, q); }); });
}

// A grid's surface: its corners and its holes' corners, as a set, and its normal.
[[nodiscard]] std::vector<Vec3> gridPoints(const Grid& g)
{
    const Vec3 u = g.du * static_cast<float>(g.nu), v = g.dv * static_cast<float>(g.nv);
    std::vector<Vec3> points{g.origin, g.origin + u, g.origin + v, g.origin + u + v};
    for (const Rect& h : g.holes) {
        for (const Vec3 p : {Vec3{h.x0, g.origin.y, h.z0}, Vec3{h.x1, g.origin.y, h.z0}, Vec3{h.x0, g.origin.y, h.z1},
                             Vec3{h.x1, g.origin.y, h.z1}}) {
            points.push_back(p);
        }
    }
    return points;
}

[[nodiscard]] Grid turned(Grid g)
{
    g.origin = turn(g.origin);
    g.du = turn(g.du);
    g.dv = turn(g.dv);
    g.normal = turn(g.normal);
    for (Rect& h : g.holes) {
        const Vec3 a = turn(Vec3{h.x0, 0.0f, h.z0}), b = turn(Vec3{h.x1, 0.0f, h.z1});
        h = {std::min(a.x, b.x), std::min(a.z, b.z), std::max(a.x, b.x), std::max(a.z, b.z)};
    }
    return g;
}

// Whether `a`, turned a quarter, is a part of the same type with the same shape and place.
[[nodiscard]] bool turnedMatches(const ArenaPart& a, const ArenaPart& b)
{
    if (const auto* box = std::get_if<BoxPart>(&a)) {
        const auto* other = std::get_if<BoxPart>(&b);
        const Vec3 half{box->halfExtents.z, box->halfExtents.y, box->halfExtents.x};
        return other != nullptr && near(turn(box->center), other->center) && near(half, other->halfExtents);
    }
    if (const auto* mesh = std::get_if<MeshPart>(&a)) {
        const auto* other = std::get_if<MeshPart>(&b);
        return other != nullptr && mesh->grids.size() == other->grids.size() &&
               std::ranges::all_of(mesh->grids, [other](const Grid& g) {
                   const Grid t = turned(g);
                   return std::ranges::any_of(other->grids, [&t](const Grid& o) {
                       return near(t.normal, o.normal) && sameSet(gridPoints(t), gridPoints(o));
                   });
               });
    }
    return false; // Lock Yard has no wedges: its slopes are grids
}

[[nodiscard]] const ArenaDef& arena()
{
    static const ArenaDef a = lockYard();
    return a;
}

[[nodiscard]] std::shared_ptr<const PhysicsWorld> world()
{
    thread_local const std::shared_ptr<const PhysicsWorld> w =
        std::make_shared<const PhysicsWorld>(arena(), HandlingDef{});
    return w;
}

// The height of the highest upward-facing surface under (x, z), or -1000 for none.
[[nodiscard]] float floorAt(float x, float z)
{
    HitList hits;
    const kr::core::ScopedSimFpState fpState; // castSphere asserts the sim's FP state (caught under ASan)
    world()->castSphere(0.05f, {x, 30.0f, z}, {0.0f, -40.0f, 0.0f}, hits);
    for (int i = 0; i < hits.count; ++i) {
        const QueryHit& hit = hits.hits[static_cast<std::size_t>(i)];
        if (hit.normal.y > 0.5f) {
            return hit.point.y;
        }
    }
    return -1000.0f;
}

struct Area {
    float x0, z0, x1, z1;
};

[[nodiscard]] Area turnArea(Area r, int quarters)
{
    const Vec3 a = turn({r.x0, 0.0f, r.z0}, quarters), b = turn({r.x1, 0.0f, r.z1}, quarters);
    return {std::min(a.x, b.x), std::min(a.z, b.z), std::max(a.x, b.x), std::max(a.z, b.z)};
}

[[nodiscard]] bool holds(Area r, float x, float z)
{
    return x > r.x0 && x < r.x1 && z > r.z0 && z < r.z1;
}

// The zones: the deck (its top and slopes, inside the foot), the four yards (yard q holds the point (30, 30) turned q
// times) and the four basins (basin q is the north one turned q times). Basin q's ends are in yards q and q + 3.
constexpr int kDeck = 0, kZones = 9;
[[nodiscard]] constexpr int yard(int q)
{
    return 1 + q;
}
[[nodiscard]] constexpr int basin(int q)
{
    return 5 + q;
}
constexpr Area kBasin{-kBasinHalfLength, kBasinZ0, kBasinHalfLength, kYardHalf};

[[nodiscard]] int zoneOf(float x, float z)
{
    if (std::fabs(x) < kFootHalf && std::fabs(z) < kFootHalf) {
        return kDeck;
    }
    for (int q = 0; q < 4; ++q) {
        if (holds(turnArea(kBasin, q), x, z)) {
            return basin(q);
        }
    }
    for (int q = 0; q < 4; ++q) {
        const Vec3 c = turn({1.0f, 0.0f, 1.0f}, q);
        if (x * c.x > 0.0f && z * c.z > 0.0f) {
            return yard(q);
        }
    }
    return -1;
}

// The floor's height map, every kStep m inside the walls, with the tower's and the kerbs' tops left out (a box other
// than the deck: nothing a kart drives on), and the ground walled off behind each corner's wall.
constexpr float kStep = 0.5f;
constexpr int kSamples = static_cast<int>(2.0f * kYardHalf / kStep);

struct HeightMap {
    std::vector<float> height;
    std::vector<bool> floor;
    [[nodiscard]] static float at(int i) { return -kYardHalf + kStep * (static_cast<float>(i) + 0.5f); }
    [[nodiscard]] static std::size_t index(int i, int j) { return static_cast<std::size_t>(j * kSamples + i); }
    // Two neighbouring samples a kart drives between both ways.
    [[nodiscard]] bool joined(std::size_t a, std::size_t b) const
    {
        return floor[a] && floor[b] && std::fabs(height[a] - height[b]) <= kClimb;
    }
};

[[nodiscard]] const HeightMap& heightMap()
{
    static const HeightMap map = [] {
        HeightMap m;
        m.height.resize(static_cast<std::size_t>(kSamples * kSamples));
        m.floor.resize(m.height.size());
        for (int j = 0; j < kSamples; ++j) {
            for (int i = 0; i < kSamples; ++i) {
                const float x = HeightMap::at(i), z = HeightMap::at(j);
                const bool onBox = std::ranges::any_of(arena().parts, [x, z](const ArenaPart& part) {
                    const auto* box = std::get_if<BoxPart>(&part);
                    return box != nullptr && box->center.y + box->halfExtents.y != kDeckTop &&
                           std::fabs(x - box->center.x) < box->halfExtents.x &&
                           std::fabs(z - box->center.z) < box->halfExtents.z;
                });
                const float h = floorAt(x, z);
                m.height[HeightMap::index(i, j)] = h;
                const bool walledOff =
                    std::fabs(x) + std::fabs(z) > 2.0f * kYardHalf - kChamferLeg - kStep; // and its top
                m.floor[HeightMap::index(i, j)] = !onBox && !walledOff && h > -100.0f;
            }
        }
        return m;
    }();
    return map;
}

} // namespace

TEST_SUITE("sim/lock-yard") {
TEST_CASE("Lock Yard is arena id 3, lock-yard, Lock Yard: it passes validateArena, with 16 loot points and no hazard, "
          "pad or teleporter")
{
    CHECK(arena().name == "lock-yard");
    CHECK(arena().arenaDriving); // v1.2: the corridor- and edge-aware bot driving
    CHECK(static_cast<int>(ArenaId::LockYard) == 3);
    CHECK(arenaDef(ArenaId::LockYard).name == "lock-yard");
    CHECK(parseArenaName("lock-yard") == ArenaId::LockYard);
    CHECK(arenaTitle(ArenaId::LockYard) == "Lock Yard");
    CHECK(validateArena(arena(), HandlingDef{}) == "");
    CHECK(arena().lootPoints.size() == 16);
    CHECK(arena().features.hazards.empty());
    CHECK(arena().features.pads.empty());
    CHECK(arena().features.teleporters.empty());
}

TEST_CASE("an 84 m walled square, a 24 m deck at 3 m with a tower on it and slopes to the ground, four basins 21 m "
          "wide and 2.5 m deep with a ramp at each end, and loot on all three levels")
{
    // The walls: from 6 m inside each wall's middle, a horizontal cast meets it 6 m on, at 0.5 and 1.5 m up.
    for (int q = 0; q < 4; ++q) {
        CAPTURE(q);
        for (const float y : {0.5f, 1.5f}) {
            HitList hits;
            const kr::core::ScopedSimFpState fpState; // castSphere asserts the sim's FP state (caught under ASan)
            world()->castSphere(0.05f, turn({30.0f, y, kYardHalf - 6.0f}, q), turn({0.0f, 0.0f, 10.0f}, q), hits);
            REQUIRE(hits.count > 0);
            CHECK(hits.hits[0].fraction * 10.0f == doctest::Approx(6.0f - 0.05f).epsilon(0.01));
        }
    }
    // The deck: 3 m at its corners, the tower in its centre; its slopes 1.5 m half way down, the ground at the foot.
    CHECK(floorAt(0.0f, 0.0f) == doctest::Approx(kTowerTop));
    for (int q = 0; q < 4; ++q) {
        CAPTURE(q);
        const Vec3 corner = turn({11.5f, 0.0f, 11.5f}, q), side = turn({5.0f, 0.0f, kDeckHalf + 0.5f * kSlopeRun}, q);
        const Vec3 hip = turn({kDeckHalf + 0.5f * kSlopeRun, 0.0f, kDeckHalf + 0.5f * kSlopeRun}, q);
        const Vec3 yardAtFoot = turn({kFootHalf - 1.0f, 0.0f, kFootHalf + 1.0f}, q);
        CHECK(floorAt(corner.x, corner.z) == doctest::Approx(kDeckTop));
        CHECK(floorAt(side.x, side.z) == doctest::Approx(0.5f * kDeckTop).epsilon(0.01));
        CHECK(floorAt(hip.x, hip.z) == doctest::Approx(0.5f * kDeckTop).epsilon(0.01));
        CHECK(floorAt(yardAtFoot.x, yardAtFoot.z) == doctest::Approx(0.0f).epsilon(0.01));
    }
    // Each basin: its floor at -2.5 m all the way across (at least 14 m), the deck's foot beside it, and ramps at its
    // ends that meet the yards.
    CHECK(kYardHalf - kBasinZ0 >= 14.0f);
    for (int q = 0; q < 4; ++q) {
        CAPTURE(q);
        for (float z = kBasinZ0 + 0.25f; z < kYardHalf; z += 0.5f) {
            const Vec3 p = turn({0.0f, 0.0f, z}, q);
            CHECK(floorAt(p.x, p.z) == doctest::Approx(kBasinFloor));
        }
        for (const float x : {-kBasinHalfLength - 0.25f, kBasinHalfLength + 0.25f}) { // the yards beyond its ends
            const Vec3 p = turn({x, 0.0f, 0.5f * (kBasinZ0 + kYardHalf)}, q);
            CHECK(floorAt(p.x, p.z) == doctest::Approx(0.0f).epsilon(0.01));
        }
        for (const float x : {-kBasinHalfLength + 0.25f, kBasinHalfLength - 0.25f}) { // the ramps' tops
            const Vec3 p = turn({x, 0.0f, 0.5f * (kBasinZ0 + kYardHalf)}, q);
            CHECK(floorAt(p.x, p.z) > -0.12f);
        }
    }
    int deck = 0, ground = 0, basins = 0;
    for (const Vec3 p : arena().lootPoints) {
        deck += p.y == kDeckTop ? 1 : 0;
        ground += p.y == 0.0f ? 1 : 0;
        basins += p.y == kBasinFloor ? 1 : 0;
    }
    CHECK(deck == 4);
    CHECK(ground == 8);
    CHECK(basins == 4);
}

TEST_CASE("a quarter turn about the centre maps the spawns, loot points, parts and props onto themselves")
{
    const ArenaDef& a = arena();
    for (const SpawnPoint& s : a.spawns) {
        CHECK(std::ranges::any_of(a.spawns, [&s](const SpawnPoint& o) {
            return near(turn(s.ground), o.ground) && sameYaw(s.yawRad + kHalfPi, o.yawRad);
        }));
    }
    for (const Vec3 p : a.lootPoints) {
        CHECK(std::ranges::any_of(a.lootPoints, [p](Vec3 o) { return near(turn(p), o); }));
    }
    for (std::size_t i = 0; i < a.parts.size(); ++i) {
        CAPTURE(i);
        CHECK(std::ranges::any_of(a.parts, [&](const ArenaPart& o) { return turnedMatches(a.parts[i], o); }));
    }
    for (const PropPlacement& p : a.props) {
        CHECK(std::ranges::any_of(a.props, [&p](const PropPlacement& o) {
            return o.kind == p.kind && near(turn(p.ground), o.ground) && o.scale == p.scale &&
                   sameYaw(p.yawRad + kHalfPi, o.yawRad);
        }));
    }
    // 8 different places, the first four seats in four different yards.
    std::set<std::pair<int, int>> places;
    for (const SpawnPoint& s : a.spawns) {
        places.insert({static_cast<int>(std::lround(s.ground.x)), static_cast<int>(std::lround(s.ground.z))});
    }
    CHECK(places.size() == 8);
    for (int seat = 1; seat < 4; ++seat) {
        CHECK(std::ranges::none_of(a.spawns.begin(), a.spawns.begin() + seat, [&](const SpawnPoint& o) {
            return sameYaw(o.yawRad, a.spawns[static_cast<std::size_t>(seat)].yawRad);
        }));
    }
}

TEST_CASE("nothing hangs overhead: every box stands on the ground, the deck or a basin's floor, and no surface faces "
          "down")
{
    for (const ArenaPart& part : arena().parts) {
        if (const auto* box = std::get_if<BoxPart>(&part)) {
            const Vec3 c = box->center;
            const float bottom = c.y - box->halfExtents.y;
            const bool onDeck = std::fabs(c.x) < kDeckHalf && std::fabs(c.z) < kDeckHalf;
            CAPTURE(c);
            CHECK(bottom <= (onDeck ? kDeckTop : 0.0f));
        } else {
            for (const Grid& g : std::get<MeshPart>(part).grids) {
                CHECK(g.normal.y >= 0.0f);
            }
        }
    }
}

TEST_CASE("no surface is lethal: eight karts at full throttle from their spawns for 6 s, none wrecked")
{
    MatchRules rules;
    rules.combat = true;
    Simulation sim(world(), HandlingDef{}, 1, rules);
    const float ride = rideHeight(sim.handling());
    for (std::size_t seat = 0; seat < kMaxKarts; ++seat) {
        const SpawnPoint& s = arena().spawns[seat];
        placeKart(sim.state().karts[seat], sim.handling(), s.ground + Vec3{0.0f, ride, 0.0f}, s.yawRad, 0.0f);
    }
    KartInputs inputs{};
    for (InputCmd& in : inputs) {
        in.throttle = 127;
    }
    EventBuffer events;
    for (int t = 0; t < 360; ++t) {
        events.clear();
        sim.step(inputs, events);
        for (const KartState& k : sim.state().karts) {
            REQUIRE(k.life == LifeState::Driving);
            REQUIRE_FALSE(fellOut(arena().features, k));
        }
    }
}

TEST_CASE("on the floor's height map, every zone has at least 3 ways in or out (at least 2 both ways), all of them "
          "joined, and the deck drops into every basin")
{
    const HeightMap& m = heightMap();
    std::set<std::pair<int, int>> both, drops; // zone pairs: driven both ways; dropped from the first to the second
    for (int j = 0; j < kSamples; ++j) {
        for (int i = 0; i < kSamples; ++i) {
            const std::size_t a = HeightMap::index(i, j);
            for (const auto& [di, dj] : {std::pair{1, 0}, std::pair{0, 1}}) {
                if (i + di >= kSamples || j + dj >= kSamples) {
                    continue;
                }
                const std::size_t b = HeightMap::index(i + di, j + dj);
                const int za = zoneOf(HeightMap::at(i), HeightMap::at(j));
                const int zb = zoneOf(HeightMap::at(i + di), HeightMap::at(j + dj));
                if (za == zb || za < 0 || zb < 0 || !m.floor[a] || !m.floor[b]) {
                    continue;
                }
                if (m.joined(a, b)) {
                    both.insert({za, zb});
                    both.insert({zb, za});
                } else {
                    drops.insert(m.height[a] > m.height[b] ? std::pair{za, zb} : std::pair{zb, za});
                }
            }
        }
    }
    std::array<std::set<int>, kZones> twoWay, ways;
    for (const auto& [a, b] : both) {
        twoWay[static_cast<std::size_t>(a)].insert(b);
        ways[static_cast<std::size_t>(a)].insert(b);
    }
    for (const auto& [from, to] : drops) {
        ways[static_cast<std::size_t>(from)].insert(to);
        ways[static_cast<std::size_t>(to)].insert(from);
    }
    for (int z = 0; z < kZones; ++z) {
        CAPTURE(z);
        CHECK(ways[static_cast<std::size_t>(z)].size() >= 3);
        CHECK(twoWay[static_cast<std::size_t>(z)].size() >= 2);
    }
    for (int q = 0; q < 4; ++q) {
        CAPTURE(q);
        CHECK(twoWay[kDeck].contains(yard(q)));
        CHECK(drops.contains({kDeck, basin(q)}));
        CHECK(twoWay[static_cast<std::size_t>(basin(q))] == std::set<int>{yard(q), yard((q + 3) % 4)});
    }
    // Driven both ways, every zone reaches every other.
    std::set<int> seen{kDeck};
    for (bool grew = true; grew;) {
        grew = false;
        for (const auto& [a, b] : both) {
            grew = (seen.contains(a) && seen.insert(b).second) || grew;
        }
    }
    CHECK(seen.size() == kZones);
}

TEST_CASE("no drivable place is narrower than a kart's U-turn (13.2 m) along both axes, and every spawn faces 10 m of "
          "open floor in its yard")
{
    const HeightMap& m = heightMap();
    // Each sample's run along x and along z: the samples joined to it in a line, in metres.
    std::vector<float> runX(m.height.size()), runZ(m.height.size());
    const auto runs = [&m](std::vector<float>& out, bool alongX) {
        for (int line = 0; line < kSamples; ++line) {
            int start = 0;
            for (int k = 1; k <= kSamples; ++k) {
                const auto at = [&](int s) { return alongX ? HeightMap::index(s, line) : HeightMap::index(line, s); };
                if (k < kSamples && m.joined(at(k - 1), at(k))) {
                    continue;
                }
                for (int s = start; s < k; ++s) {
                    out[at(s)] = kStep * static_cast<float>(k - start);
                }
                start = k;
            }
        }
    };
    runs(runX, true);
    runs(runZ, false);
    int narrow = 0, samples = 0;
    for (int j = 0; j < kSamples; ++j) {
        for (int i = 0; i < kSamples; ++i) {
            const std::size_t s = HeightMap::index(i, j);
            if (!m.floor[s]) {
                continue;
            }
            ++samples;
            if (std::min(runX[s], runZ[s]) < kUTurn) {
                ++narrow;
                MESSAGE("narrow at (", HeightMap::at(i), ", ", HeightMap::at(j), "): ", runX[s], " by ", runZ[s]);
            }
        }
    }
    CHECK(samples > kSamples * kSamples / 2);
    CHECK(narrow == 0);

    for (std::size_t seat = 0; seat < kMaxKarts; ++seat) {
        CAPTURE(seat);
        const SpawnPoint& s = arena().spawns[seat];
        const Vec3 forward{std::sin(s.yawRad), 0.0f, std::cos(s.yawRad)};
        CHECK(zoneOf(s.ground.x, s.ground.z) >= yard(0));
        CHECK(zoneOf(s.ground.x, s.ground.z) <= yard(3));
        float last = s.ground.y;
        for (float d = kStep; d <= 10.0f; d += kStep) {
            const Vec3 p = s.ground + forward * d;
            const float h = floorAt(p.x, p.z);
            CHECK(std::fabs(h - last) <= 0.5f * kClimb);
            last = h;
            HitList hits;                             // and nothing stands in the way at a kart's height
            const kr::core::ScopedSimFpState fpState; // castSphere asserts the sim's FP state (caught under ASan)
            world()->castSphere(0.3f, p + Vec3{0.0f, h + 0.6f - p.y, 0.0f} - forward * kStep, forward * kStep, hits);
            CHECK(hits.count == 0);
        }
    }
}

TEST_CASE("props: up to 400 of up to 6 kinds, each on a box's top, clear of spawns and loot")
{
    const ArenaDef& a = arena();
    REQUIRE(!a.props.empty());
    CHECK(a.props.size() <= 400);
    std::set<PropKind> kinds;
    for (const PropPlacement& p : a.props) {
        kinds.insert(p.kind);
    }
    CHECK(kinds.size() <= 6);
    const auto planar = [](Vec3 p, Vec3 q) { return std::hypot(p.x - q.x, p.z - q.z); };
    for (std::size_t i = 0; i < a.props.size(); ++i) {
        CAPTURE(i);
        const Vec3 g = a.props[i].ground;
        for (const SpawnPoint& s : a.spawns) {
            CHECK(planar(g, s.ground) >= 1.5f);
        }
        for (const Vec3 l : a.lootPoints) {
            CHECK(planar(g, l) >= 1.5f);
        }
        CHECK(std::ranges::any_of(a.parts, [g](const ArenaPart& part) {
            const auto* box = std::get_if<BoxPart>(&part);
            return box != nullptr && std::fabs(g.x - box->center.x) <= box->halfExtents.x &&
                   std::fabs(g.z - box->center.z) <= box->halfExtents.z &&
                   std::fabs(g.y - (box->center.y + box->halfExtents.y)) <= kCm;
        }));
    }
}

TEST_CASE("Lock Yard stays within the body budget: at most 400 bodies")
{
    CHECK(world()->bodyCount() <= 400);
}
} // TEST_SUITE("sim/lock-yard")
