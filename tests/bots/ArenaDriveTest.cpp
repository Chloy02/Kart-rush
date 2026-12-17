// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M6 FX1: the ground map (NavGraph) and the drive that keeps off lethal ground with it. Proving Grounds has no map, so
// its bots drive as M4's; on Lava Isle and Sky Docks the map marks the lava and the void, measured round rails and
// walls, and a bot left by an edge, facing it, does not go over. v1.2: arena driving is an opt-in flag; a kart in a
// lane narrower than a U-turn drives on to where it can turn; a backstop keeps the leave's point.
#include "bots/BotBrain.hpp"
#include "bots/BotDrive.hpp"
#include "bots/BotFactory.hpp"
#include "bots/BotPose.hpp"
#include "bots/BotRig.hpp"
#include "bots/NavGraph.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/tools/BotHook.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/Arenas.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <cmath>
#include <cstdint>
#include <doctest/doctest.h>
#include <memory>
#include <span>

using namespace kr;
using core::Vec3;

namespace {

// One normal bot alone on the arena, placed at `at` facing yawRad, for `seconds`: its uncredited falls.
int fallsAlone(const sim::ArenaDef& arena, Vec3 at, float yawRad, int seconds)
{
    const sim::MatchRules rules = test::botCombatRules(seconds);
    test::BotRig rig(arena, rules);
    rig.place(0, at, yawRad);
    rig.setDriver(0, test::makeBot(0, sim::BotLevel::Normal, 0x01, rules, 1, arena));
    int falls = 0;
    rig.run(seconds * sim::kTickHz, [&](const sim::WorldState&, std::span<const sim::SimEvent> events) {
        for (const sim::SimEvent& e : events) {
            falls += e.kind == sim::EventKind::KartWrecked && e.seatA == 0 && e.seatB >= sim::kMaxKarts;
        }
    });
    return falls;
}

// A live kart at `ground` facing yawRad (0 is +z), moving along its forward at speed.
sim::KartState& put(sim::WorldState& w, uint8_t seat, Vec3 ground, float yawRad, float speed = 0.0f)
{
    const sim::HandlingDef h;
    sim::placeKart(w.karts.at(seat), h, ground + Vec3{0.0f, sim::rideHeight(h), 0.0f}, yawRad, speed);
    return w.karts.at(seat);
}

// A normal bot in seat 0 on Lava Isle's shared graph.
std::unique_ptr<bots::BotBrain> lavaBrain()
{
    const sim::ArenaDef lava = sim::lavaIsle();
    sim::BotRequest r;
    r.arena = &lava;
    r.rules = test::botCombatRules();
    r.seat = 0;
    r.botMask = 0xFF;
    r.level = sim::BotLevel::Normal;
    return std::make_unique<bots::BotBrain>(bots::sharedNavGraph(lava, sim::HandlingDef{}), r);
}

// The server's start-up plans from one state, then the plan 12 ticks on.
void planFrom(bots::BotBrain& b, const sim::WorldState& w)
{
    for (int ahead = 0; ahead <= bots::kPlanAheadTicks; ++ahead) {
        static_cast<void>(b.think(w, 0, w.tick + static_cast<sim::Tick>(ahead)));
    }
}

// The brain's aim, ahead of seat 0's planned pose (cosine above 0).
bool aimAhead(const bots::BotBrain& b, const sim::WorldState& w)
{
    const bots::PlannedPose p = bots::plannedPose(w.karts[0]);
    const Vec3 to = b.aim() - p.position;
    return to.x * p.forward.x + to.z * p.forward.z > 0.0f;
}

} // namespace

TEST_SUITE("bots/arena-drive") {
TEST_CASE("Proving Grounds has no ground map, so its bots drive as M4's")
{
    const auto pg = test::provingGroundsNav();
    CHECK_FALSE(pg->hasGround());
    CHECK(std::isinf(pg->lethalDistance(sim::proving::kOpenSiteCentre)));
}

TEST_CASE("arena driving is opt-in (v1.2): off on Proving Grounds, on for Lava Isle and Sky Docks, and an arena with "
          "no hazard boxes that opts in gets a ground map whose walled floor is nowhere near lethal")
{
    CHECK_FALSE(sim::provingGrounds().arenaDriving);
    CHECK(sim::lavaIsle().arenaDriving);
    CHECK(sim::skyDocks().arenaDriving);
    sim::ArenaDef walled = sim::provingGrounds(); // no hazards: only where there is no floor is lethal
    walled.arenaDriving = true;
    const bots::NavGraph g(walled, sim::HandlingDef{});
    REQUIRE(g.hasGround());
    CHECK(g.lethalDistance(sim::proving::kOpenSiteCentre) > 20.0f);
    CHECK_FALSE(std::isinf(g.lethalDistance(sim::proving::kOpenSiteCentre)));
}

TEST_CASE("uTurnRoom (v1.2): none on Lava Isle's 8 m outer road, room on its open floor")
{
    const sim::HandlingDef h;
    const auto lava = bots::sharedNavGraph(sim::lavaIsle(), h);
    sim::KartState k{};
    sim::placeKart(k, h, Vec3{43.0f, sim::rideHeight(h), 30.0f}, 0.0f, 8.0f); // the east road, heading north
    CHECK_FALSE(bots::uTurnRoom(bots::plannedPose(k), *lava, h));
    sim::placeKart(k, h, Vec3{0.0f, sim::rideHeight(h), 30.0f}, 0.0f, 8.0f); // north of the pit, 17 m from the rim
    CHECK(bots::uTurnRoom(bots::plannedPose(k), *lava, h));
}

TEST_CASE("lane discipline (v1.2): with its target behind, a kart on Lava Isle's outer road drives on, where on the "
          "open floor it turns round")
{
    struct Case {
        const char* where;
        Vec3 me, them;
        bool ahead;
    };
    for (const Case& c : {Case{"the east road", {43.0f, 0.0f, 30.0f}, {43.0f, 0.0f, 5.0f}, true},
                          Case{"the open floor", {0.0f, 0.0f, 30.0f}, {0.0f, 0.0f, 14.0f}, false}}) {
        CAPTURE(c.where);
        sim::WorldState w = sim::emptyWorld(1);
        w.tick = 600;
        sim::KartState& me = put(w, 0, c.me, 0.0f, 8.0f); // heading north, the target south of it
        me.weapon = static_cast<uint8_t>(sim::WeaponKind::TriRockets);
        me.ammo = sim::weaponDef(sim::WeaponKind::TriRockets).ammo;
        put(w, 1, c.them, 0.0f);
        const auto b = lavaBrain();
        planFrom(*b, w);
        REQUIRE(b->goal() == bots::BotBrain::Goal::Target);
        CHECK(aimAhead(*b, w) == c.ahead);
    }
}

TEST_CASE("a backstop during a leave keeps the leave's point (v1.2), though the kart has turned round since")
{
    // A kart that never moves: the watchdog leaves at 1.5 s for the point most nearly ahead; turned round at 1.7 s,
    // the backstop at 2.5 s keeps that point (picked afresh, it would lie the other way), so the aim holds.
    sim::WorldState w = sim::emptyWorld(1);
    w.tick = 600;
    put(w, 0, {0.0f, 0.0f, 30.0f}, 0.0f);
    put(w, 1, {-30.0f, 0.0f, -30.0f}, 0.0f);
    const auto b = lavaBrain();
    planFrom(*b, w);
    const sim::Tick start = w.tick;
    Vec3 before{};
    while (w.tick < start + 160) {
        ++w.tick;
        if (w.tick == start + 100) {
            put(w, 0, {0.0f, 0.0f, 30.0f}, 3.1415927f);
        }
        static_cast<void>(b->think(w, 0, w.tick + bots::kPlanAheadTicks));
        if (w.tick == start + 120) {
            REQUIRE(b->goal() == bots::BotBrain::Goal::Recover);
            before = b->aim();
        }
    }
    CHECK(b->goal() == bots::BotBrain::Goal::Recover);
    CHECK(b->aim() == before);
}

TEST_CASE("Lava Isle's ground map: the pit is lethal, its rim 3 m off is near it, and the rim wall shuts the sea out")
{
    const auto lava = bots::sharedNavGraph(sim::lavaIsle(), sim::HandlingDef{});
    REQUIRE(lava->hasGround());
    CHECK(lava->lethalDistance({5.0f, 0.0f, 0.0f}) == 0.0f); // over the pit's lava (v1.1: the spire stands at 0, 0)
    CHECK(lava->lethalDistance({12.0f, 0.0f, 0.0f}) == doctest::Approx(3.3).epsilon(0.1)); // 3 m from its edge
    CHECK(lava->lethalDistance({45.0f, 0.0f, 0.0f}) > 20.0f);  // by the rim wall: the lava sea is behind it
    CHECK(lava->lethalDistance({32.0f, 3.0f, 32.0f}) > 20.0f); // a plateau: its drop is not lethal
}

TEST_CASE("Sky Docks' ground map: the docks' open edges are near the void, the railed hub and bridges are not")
{
    const auto sky = bots::sharedNavGraph(sim::skyDocks(), sim::HandlingDef{});
    REQUIRE(sky->hasGround());
    CHECK(sky->lethalDistance({20.0f, 0.0f, 35.0f}) == 0.0f); // off the north dock's east edge
    CHECK(sky->lethalDistance({0.0f, 0.0f, 35.0f}) == doctest::Approx(10.0).epsilon(0.1)); // the dock's middle
    CHECK(sky->lethalDistance({0.0f, 0.0f, 0.0f}) > 20.0f);                                // the hub: railed all round
    CHECK(sky->lethalDistance({0.0f, 0.0f, 20.0f}) > 5.0f); // a bridge: railed, the void 5 m off behind the rail
    // Tops are to Recast's 0.2 m cell height, rounded up.
    CHECK(std::fabs(sky->groundTop({0.0f, 0.0f, 35.0f}) - 0.0f) <= 0.21f); // the deck
    CHECK(std::fabs(sky->groundTop({4.9f, 0.0f, 20.0f}) - 0.8f) <= 0.21f); // a bridge rail (FX4: at x +-5)
    CHECK(std::isinf(sky->groundTop({20.0f, 0.0f, 35.0f})));               // the void
}

TEST_CASE("a bot left 3 m from a lethal edge, facing it, does not go over in 10 s (Sky Docks' docks, Lava Isle's pit)")
{
    // North dock: its east edge at x 10; its far end at z 49. Lava Isle: the pit's east edge at x 9.
    struct Start {
        const char* where;
        Vec3 at;
        float yawRad;
    };
    const sim::ArenaDef sky = sim::skyDocks(), lava = sim::lavaIsle();
    for (const Start& s : {Start{"Sky Docks, the north dock's east edge", {7.0f, 0.0f, 37.0f}, 1.5707964f},
                           Start{"Sky Docks, the north dock's far end", {-4.0f, 0.0f, 46.0f}, 0.0f},
                           Start{"Sky Docks, the north dock's west edge", {-7.0f, 0.0f, 42.0f}, -1.5707964f},
                           Start{"Lava Isle, the pit's east edge", {12.0f, 0.0f, 4.0f}, -1.5707964f}}) {
        CAPTURE(s.where);
        CHECK(fallsAlone(s.where[0] == 'S' ? sky : lava, s.at, s.yawRad, 10) == 0);
    }
}
TEST_CASE("escape (FX3): the longer clear straight way, on or back, as a recovery; back, on a bridge facing a rail; "
          "FX6: from a point, the clear way that ends farthest from it")
{
    const sim::HandlingDef h;
    const auto sky = bots::sharedNavGraph(sim::skyDocks(), h);
    // The north dock: its far end at z 49, its bridge from z 25 to 15 between rails at x +-5 (FX4). Yaw 0 faces north.
    const auto escapeFrom = [&](Vec3 at, float yawRad, bots::DriveMemory& m, const Vec3* from = nullptr) {
        sim::KartState k{};
        sim::placeKart(k, h, at + Vec3{0.0f, sim::rideHeight(h), 0.0f}, yawRad, 0.0f);
        return bots::escape(k, *sky, h, m, from);
    };
    bots::DriveMemory open, nearEnd, bridge;
    CHECK(escapeFrom({0.0f, 0.0f, 33.0f}, 0.0f, open) == 1.0f); // 10 m clear both ways: on
    CHECK(open.recoverTicks > 0);
    CHECK(open.recoverThrottle == 127);
    CHECK(open.recoverSteer == 0);
    CHECK(escapeFrom({0.0f, 0.0f, 46.0f}, 0.0f, nearEnd) == -1.0f); // the void 3 m on: back
    CHECK(nearEnd.recoverThrottle == -127);
    // FX4: across the 10 m bridge, 2.5 m off its middle, the rail is 2 m on and 7 m back.
    CHECK(escapeFrom({2.5f, 0.0f, 20.0f}, 1.5707964f, bridge) == -1.0f);
    CHECK(bridge.recoverThrottle == -127);
    // FX6: the backstop's, away from a disc's centre there: straight across, both ends lie within 7 m of it, so an arc
    // that turns along the bridge.
    bots::DriveMemory along;
    const Vec3 centre{2.5f, 0.0f, 20.0f};
    CHECK(escapeFrom(centre, 1.5707964f, along, &centre) != 0.0f);
    CHECK(along.recoverSteer != 0);
}
} // TEST_SUITE("bots/arena-drive")
