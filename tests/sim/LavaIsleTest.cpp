// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M6 Task 4: Lava Isle (D8). It passes validateArena; it is the same after a quarter turn about its centre (spawns,
// loot points, parts, props and hazards); a kart driven up any of the eight ramps ends on its plateau; the pit and the
// sea wreck a kart; no kart leaves its spawn into lava; its props stand clear of spawns and loot, never on the open
// floor; and it stays within the body budget. v1.1 (P1-6): a spire in the pit blocks the line across it.
#include "sim/world/LavaIsle.hpp"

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
#include <cmath>
#include <cstddef>
#include <doctest/doctest.h>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

using namespace kr::sim;
using kr::core::Vec3;
using kr::test::KartInputs;

namespace {

constexpr float kCm = 0.01f;

[[nodiscard]] bool near(Vec3 a, Vec3 b)
{
    return kr::core::lengthSq(a - b) <= kCm * kCm;
}

[[nodiscard]] bool sameYaw(float a, float b)
{
    return std::fabs(std::remainder(a - b, 2.0f * kr::core::kPi)) < 1e-3f;
}

// A quarter turn about the arena's centre (the test's own): east goes to south, north to east.
[[nodiscard]] Vec3 turn(Vec3 v)
{
    return {v.z, v.y, -v.x};
}

[[nodiscard]] Vec3 turn(Vec3 v, int quarters)
{
    for (int i = 0; i < quarters; ++i) {
        v = turn(v);
    }
    return v;
}

[[nodiscard]] bool sameSet(const std::vector<Vec3>& a, const std::vector<Vec3>& b)
{
    return a.size() == b.size() &&
           std::ranges::all_of(a, [&b](Vec3 p) { return std::ranges::any_of(b, [p](Vec3 q) { return near(p, q); }); });
}

// What decides a grid's surface: its four corners and its holes' corners (at its origin's height), as a set, and its
// normal.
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

[[nodiscard]] bool sameGrid(const Grid& a, const Grid& b)
{
    return near(a.normal, b.normal) && sameSet(gridPoints(a), gridPoints(b));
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
                   return std::ranges::any_of(other->grids, [t = turned(g)](const Grid& o) { return sameGrid(t, o); });
               });
    }
    return false; // Lava Isle has no wedges (D8: its ramps are grids)
}

[[nodiscard]] const ArenaDef& arena()
{
    static const ArenaDef a = lavaIsle();
    return a;
}

[[nodiscard]] std::shared_ptr<const PhysicsWorld> world()
{
    thread_local const std::shared_ptr<const PhysicsWorld> w =
        std::make_shared<const PhysicsWorld>(arena(), HandlingDef{});
    return w;
}

[[nodiscard]] MatchRules combatRules()
{
    MatchRules rules;
    rules.combat = true;
    return rules;
}

[[nodiscard]] bool inNorthEastPlateau(Vec3 p)
{
    using namespace lava;
    return p.x > kPlateauNear && p.x < kPlateauFar && p.z > kPlateauNear && p.z < kPlateauFar && p.y > kPlateauTop;
}

[[nodiscard]] KartState kartAt(Vec3 p)
{
    KartState k{};
    k.position = p;
    return k;
}

} // namespace

TEST_SUITE("sim/lava-isle") {
TEST_CASE("Lava Isle is the registry's arena, passes validateArena and keeps 16 loot points")
{
    CHECK(arena().name == "lava-isle");
    CHECK(arenaDef(ArenaId::LavaIsle).name == "lava-isle");
    CHECK(validateArena(arena(), HandlingDef{}) == "");
    CHECK(arena().lootPoints.size() == 16);
    CHECK(arena().arenaDriving);
    CHECK(arena().features.pads.empty());
    CHECK(arena().features.teleporters.empty());
}

TEST_CASE("a quarter turn about the centre maps the spawns, loot points, parts, props and hazards onto themselves")
{
    const ArenaDef& a = arena();
    for (const SpawnPoint& s : a.spawns) {
        CAPTURE(s.ground.x);
        CAPTURE(s.ground.z);
        CHECK(std::ranges::any_of(a.spawns, [&s](const SpawnPoint& o) {
            return near(turn(s.ground), o.ground) && sameYaw(s.yawRad + 0.5f * kr::core::kPi, o.yawRad);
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
                   sameYaw(p.yawRad + 0.5f * kr::core::kPi, o.yawRad);
        }));
    }
    for (const HazardBox& h : a.features.hazards) {
        const Vec3 c = turn(0.5f * (h.min + h.max)), e = h.max - h.min;
        CHECK(std::ranges::any_of(a.features.hazards, [&](const HazardBox& o) {
            return o.kind == h.kind && near(c, 0.5f * (o.min + o.max)) && near({e.z, e.y, e.x}, o.max - o.min);
        }));
    }
    // The spawns are 8 different places, and the first four seats stand on four different sides.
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

TEST_CASE("a solid 4 x 4 m basalt spire stands in the pit's centre up to about +8 m and blocks the spawn-to-spawn line "
          "across the pit")
{
    using namespace lava;
    const auto it = std::ranges::find_if(arena().parts, [](const ArenaPart& part) {
        const auto* b = std::get_if<BoxPart>(&part);
        return b != nullptr && std::fabs(b->center.x) < kCm && std::fabs(b->center.z) < kCm;
    });
    REQUIRE(it != arena().parts.end());
    const BoxPart& spire = std::get<BoxPart>(*it);
    CHECK(spire.halfExtents.x == doctest::Approx(2.0f));
    CHECK(spire.halfExtents.z == doctest::Approx(2.0f));
    CHECK(spire.center.y - spire.halfExtents.y == doctest::Approx(kPitFloor)); // it stands on the pit's floor
    CHECK(spire.center.y + spire.halfExtents.y == doctest::Approx(8.0f).epsilon(0.1));
    CHECK(spire.halfExtents.x < kPitHalf - 4.0f); // inside the lava, out of a kart's reach

    // Seats 0 and 1, 2 and 3, 4 and 5, 6 and 7 start across the pit from each other: a sphere cast from one to the
    // other, at a kart's centre and 2 m above it, meets the spire.
    const float ride = rideHeight(HandlingDef{});
    for (std::size_t seat = 0; seat < kMaxKarts; seat += 2) {
        for (const float up : {ride, ride + 2.0f}) {
            CAPTURE(seat);
            CAPTURE(up);
            const Vec3 from = arena().spawns[seat].ground + Vec3{0.0f, up, 0.0f};
            const Vec3 to = arena().spawns[seat + 1].ground + Vec3{0.0f, up, 0.0f};
            HitList hits;
            const kr::core::ScopedSimFpState fpState; // castSphere asserts the sim's FP state (caught under ASan)
            world()->castSphere(0.1f, from, to - from, hits);
            CHECK(std::any_of(hits.hits.begin(), hits.hits.begin() + hits.count, [&spire](const QueryHit& h) {
                return std::fabs(h.point.x) <= spire.halfExtents.x + kCm &&
                       std::fabs(h.point.z) <= spire.halfExtents.z + kCm;
            }));
        }
    }
}

TEST_CASE("each of the eight ramps takes a kart from its foot onto its plateau within 180 ticks")
{
    using namespace lava;
    const HandlingDef h;
    const float ride = rideHeight(h);
    constexpr float halfPi = 0.5f * kr::core::kPi;
    // The north-east plateau's two ramps, 1 m before the foot, on the ramp's centre line: the west face's, rising
    // east, and the south face's, rising north.
    struct Start {
        Vec3 ground;
        float yawRad;
    };
    const Start ramps[2] = {{{kPlateauNear - kRampRun - 1.0f, 0.0f, kPlateauNear + 0.5f * kRampWidth}, halfPi},
                            {{kPlateauNear + 0.5f * kRampWidth, 0.0f, kPlateauNear - kRampRun - 1.0f}, 0.0f}};
    for (int quarter = 0; quarter < 4; ++quarter) {
        for (const Start& ramp : ramps) {
            CAPTURE(quarter);
            CAPTURE(ramp.yawRad);
            Simulation sim(world(), h);
            placeKart(sim.state().karts[0], h, turn(ramp.ground, quarter) + Vec3{0.0f, ride, 0.0f},
                      ramp.yawRad + halfPi * static_cast<float>(quarter), 0.0f);
            KartInputs inputs{};
            inputs[0].throttle = 127;
            EventBuffer events;
            for (int t = 0; t < 180; ++t) {
                events.clear();
                sim.advance(inputs, events);
            }
            // Turned back to the north-east corner, the kart stands on that plateau.
            const Vec3 p = turn(sim.state().karts[0].position, 4 - quarter);
            CAPTURE(p.x);
            CAPTURE(p.y);
            CAPTURE(p.z);
            CHECK(inNorthEastPlateau(p));
            CHECK(sim.state().karts[0].life == LifeState::Driving);
        }
    }
}

TEST_CASE("the pit and the sea are lava: a kart driven into the pit is wrecked as Void, and one beyond the rim falls "
          "out")
{
    using namespace lava;
    const ArenaFeatures& f = arena().features;
    CHECK(fellOut(f, kartAt({0.0f, 0.5f * (kPitFloor + kLavaTop), 0.0f})));
    REQUIRE(hazardAt(f, {0.0f, -2.0f, 0.0f}) != nullptr);
    CHECK(hazardAt(f, {0.0f, -2.0f, 0.0f})->kind == HazardKind::Lava);
    for (int quarter = 0; quarter < 4; ++quarter) { // beyond each wall's middle and each corner, below the lava's top
        CHECK(fellOut(f, kartAt(turn({0.0f, -2.0f, kIslandHalf + 2.0f}, quarter))));
        CHECK(fellOut(f, kartAt(turn({kIslandHalf + 2.0f, -2.0f, kIslandHalf + 2.0f}, quarter))));
        CHECK(fellOut(f, kartAt(turn({-30.0f, -2.0f, kIslandHalf + 30.0f}, quarter))));
    }
    const float ride = rideHeight(HandlingDef{});
    for (const SpawnPoint& s : arena().spawns) {
        CHECK_FALSE(fellOut(f, kartAt(s.ground + Vec3{0.0f, ride, 0.0f})));
    }

    // A kart on the north side drives south, straight into the pit.
    Simulation sim(world(), HandlingDef{}, 1, combatRules());
    placeKart(sim.state().karts[0], sim.handling(), {0.0f, ride, 20.0f}, kr::core::kPi, 0.0f);
    KartInputs inputs{};
    inputs[0].throttle = 127;
    EventBuffer events;
    bool wrecked = false;
    for (int t = 0; t < 240 && !wrecked; ++t) {
        events.clear();
        sim.step(inputs, events);
        wrecked = sim.state().karts[0].life == LifeState::Wrecked;
    }
    REQUIRE(wrecked);
    REQUIRE(events.count == 1);
    CHECK(events.items[0].kind == EventKind::KartWrecked);
    CHECK(events.items[0].reserved == static_cast<uint8_t>(DamageCause::Void));
    const Vec3 p = sim.state().karts[0].position;
    CHECK(std::fabs(p.x) < kPitHalf);
    CHECK(std::fabs(p.z) < kPitHalf);
    CHECK(p.y < kLavaTop);
}

TEST_CASE("no kart leaves its spawn into lava: eight karts at full throttle for 3 s, none wrecked")
{
    Simulation sim(world(), HandlingDef{}, 1, combatRules());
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
    for (int t = 0; t < 180; ++t) {
        events.clear();
        sim.step(inputs, events);
        for (const KartState& k : sim.state().karts) {
            REQUIRE(k.life == LifeState::Driving);
        }
    }
}

TEST_CASE("props: up to 400 of up to 6 kinds, clear of spawns and loot, each on a box's top or in lava, never on the "
          "open floor")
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
        const bool onBox = std::ranges::any_of(a.parts, [g](const ArenaPart& part) {
            const auto* box = std::get_if<BoxPart>(&part);
            return box != nullptr && std::fabs(g.x - box->center.x) <= box->halfExtents.x &&
                   std::fabs(g.z - box->center.z) <= box->halfExtents.z &&
                   std::fabs(g.y - (box->center.y + box->halfExtents.y)) <= kCm;
        });
        const bool inLava = std::ranges::any_of(a.features.hazards, [g](const HazardBox& hz) {
            return hz.kind == HazardKind::Lava && g.x >= hz.min.x && g.x < hz.max.x && g.z >= hz.min.z &&
                   g.z < hz.max.z && g.y < hz.max.y;
        });
        CHECK((onBox || inLava));
    }
}

TEST_CASE("Lava Isle stays within the body budget: at most 400 bodies")
{
    CHECK(world()->bodyCount() <= 400);
}
} // TEST_SUITE("sim/lava-isle")
