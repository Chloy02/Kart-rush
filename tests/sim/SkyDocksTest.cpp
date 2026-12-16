// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M6 Task 5: Sky Docks (D8). It passes validateArena; it is two-fold symmetric; the bridges are the only ground route
// from a dock to the hub; each pad's launch lands on its target dock (a ballistic check, as the plan asks); each
// teleporter exits on the far dock, clear of its partner's box; the void box lies under everything at y < -12, so a
// bump-off is credited; and the prop rules and the body count hold.
#include "sim/world/SkyDocks.hpp"

#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/Arenas.hpp"
#include "sim/world/EntityCollision.hpp"
#include "sim/world/PhysicsWorld.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <doctest/doctest.h>
#include <memory>
#include <optional>
#include <span>
#include <variant>
#include <vector>

using namespace kr::sim;
using kr::core::kHalfPi;
using kr::core::kPi;
using kr::core::kTwoPi;
using kr::core::Vec3;

namespace {

using Inputs = std::array<InputCmd, kMaxKarts>;

// Sky Docks' world with the default handling, built once per thread (a PhysicsWorld belongs to its thread).
[[nodiscard]] std::shared_ptr<const PhysicsWorld> docksWorld()
{
    thread_local const std::shared_ptr<const PhysicsWorld> world =
        std::make_shared<const PhysicsWorld>(skyDocks(), HandlingDef{});
    return world;
}

[[nodiscard]] float ride()
{
    return rideHeight(HandlingDef{});
}

// The half turn about the vertical axis through the origin.
[[nodiscard]] Vec3 turned(Vec3 p)
{
    return {-p.x, p.y, -p.z};
}

[[nodiscard]] bool near(Vec3 a, Vec3 b)
{
    return kr::core::lengthSq(a - b) < 1e-4f; // 1 cm
}

// b is a turned by a half turn, as yaws.
[[nodiscard]] bool yawTurned(float a, float b)
{
    return std::fabs(std::remainder(b - a - kPi, kTwoPi)) < 1e-4f;
}

// Every item has a twin under the half turn (itself included), by `twins(item, candidate)`.
template <typename T, typename Twins> [[nodiscard]] bool halfTurnSymmetric(std::span<const T> items, Twins twins)
{
    return std::all_of(items.begin(), items.end(), [&](const T& a) {
        return std::any_of(items.begin(), items.end(), [&](const T& b) { return twins(a, b); });
    });
}

struct XzRect {
    float x0, z0, x1, z1;
    [[nodiscard]] bool holds(Vec3 p, float margin = 0.0f) const
    {
        return p.x >= x0 + margin && p.x <= x1 - margin && p.z >= z0 + margin && p.z <= z1 - margin;
    }
};

[[nodiscard]] XzRect dockRect(sky::Dock d)
{
    const Vec3 a = sky::onDock(d, {-sky::kDockHalfWidth, 0.0f, sky::kDockNear});
    const Vec3 b = sky::onDock(d, {sky::kDockHalfWidth, 0.0f, sky::kDockFar});
    return {std::min(a.x, b.x), std::min(a.z, b.z), std::max(a.x, b.x), std::max(a.z, b.z)};
}

constexpr XzRect kHub{-sky::kHubHalf, -sky::kHubHalf, sky::kHubHalf, sky::kHubHalf};

[[nodiscard]] std::optional<sky::Dock> dockAt(Vec3 p)
{
    for (const sky::Dock d : sky::kDocks) {
        if (dockRect(d).holds(p)) {
            return d;
        }
    }
    return std::nullopt;
}

// The yaw that faces along the north dock's local yaw on dock d.
[[nodiscard]] float yawOnDock(sky::Dock d, float localYaw)
{
    return localYaw + kHalfPi * static_cast<float>(d);
}

// The x-z distance from p to the box.
[[nodiscard]] float xzDistance(Vec3 p, Vec3 min, Vec3 max)
{
    const float dx = std::max({min.x - p.x, 0.0f, p.x - max.x});
    const float dz = std::max({min.z - p.z, 0.0f, p.z - max.z});
    return std::sqrt(dx * dx + dz * dz);
}

// A kart alone on the docks, at `local` on dock d, facing localYaw there, driven with full throttle and no steer for
// up to `ticks`, or until it stands on the hub's floor (grounded at ride height, inside the hub's rails) or falls 5 m
// (before the void re-places it at its spawn). Returns which, and the lowest its centre went.
struct Drive {
    bool reachedHub = false;
    float lowestY = 0.0f;
};
[[nodiscard]] Drive driveFrom(sky::Dock d, Vec3 local, float localYaw, int ticks)
{
    Simulation sim(docksWorld(), HandlingDef{}, 1);
    KartState& k = sim.state().karts[0];
    placeKart(k, sim.handling(), sky::onDock(d, local + Vec3{0.0f, ride(), 0.0f}), yawOnDock(d, localYaw), 0.0f);
    Inputs inputs{};
    inputs[0].throttle = 127;
    EventBuffer events;
    Drive result{false, k.position.y};
    for (int t = 0; t < ticks && !result.reachedHub && result.lowestY > -5.0f; ++t) {
        events.clear();
        sim.step(inputs, events);
        result.lowestY = std::min(result.lowestY, k.position.y);
        result.reachedHub =
            kHub.holds(k.position, 2.0f) && (k.flags & kGrounded) != 0 && std::fabs(k.position.y - ride()) < 0.1f;
    }
    return result;
}

} // namespace

TEST_SUITE("sim/sky-docks") {
TEST_CASE("Sky Docks passes validateArena, with 8 spawns, 12 loot points and at most 400 bodies")
{
    const ArenaDef a = skyDocks();
    CHECK(a.name == "sky-docks");
    CHECK(validateArena(a, HandlingDef{}) == "");
    CHECK(a.lootPoints.size() == 12);
    CHECK(docksWorld()->bodyCount() <= 400);
    CHECK(a.features.pads.size() == 2);
    CHECK(a.features.teleporters.size() == 2);
}

TEST_CASE("Sky Docks is two-fold symmetric: spawns, loot points, parts, features and props, within 1 cm")
{
    const ArenaDef a = skyDocks();
    CHECK(halfTurnSymmetric<SpawnPoint>(a.spawns, [](const SpawnPoint& s, const SpawnPoint& t) {
        return near(t.ground, turned(s.ground)) && yawTurned(s.yawRad, t.yawRad);
    }));
    CHECK(halfTurnSymmetric<Vec3>(a.lootPoints, [](Vec3 p, Vec3 q) { return near(q, turned(p)); }));
    // Every part is a box (Sky Docks has no ramps), and boxes turn into boxes of the same size.
    CHECK(std::all_of(a.parts.begin(), a.parts.end(),
                      [](const ArenaPart& p) { return std::holds_alternative<BoxPart>(p); }));
    CHECK(halfTurnSymmetric<ArenaPart>(a.parts, [](const ArenaPart& p, const ArenaPart& q) {
        const auto* b = std::get_if<BoxPart>(&p);
        const auto* c = std::get_if<BoxPart>(&q);
        return b != nullptr && c != nullptr && near(c->center, turned(b->center)) &&
               near(c->halfExtents, b->halfExtents);
    }));
    // A box turned: its min and max swap in x and z.
    const auto boxTurned = [](Vec3 min, Vec3 max, Vec3 min2, Vec3 max2) {
        return near(min2, {-max.x, min.y, -max.z}) && near(max2, {-min.x, max.y, -min.z});
    };
    CHECK(halfTurnSymmetric<HazardBox>(a.features.hazards, [&](const HazardBox& h, const HazardBox& g) {
        return h.kind == g.kind && boxTurned(h.min, h.max, g.min, g.max);
    }));
    CHECK(halfTurnSymmetric<JumpPad>(a.features.pads, [&](const JumpPad& p, const JumpPad& q) {
        return boxTurned(p.min, p.max, q.min, q.max) && near(q.launch, turned(p.launch));
    }));
    CHECK(halfTurnSymmetric<Teleporter>(a.features.teleporters, [&](const Teleporter& t, const Teleporter& u) {
        return boxTurned(t.min, t.max, u.min, u.max) && near(u.exitGround, turned(t.exitGround)) &&
               yawTurned(t.exitYawRad, u.exitYawRad);
    }));
    CHECK(halfTurnSymmetric<PropPlacement>(a.props, [](const PropPlacement& p, const PropPlacement& q) {
        return p.kind == q.kind && near(q.ground, turned(p.ground)) && yawTurned(p.yawRad, q.yawRad) &&
               std::fabs(p.scale - q.scale) < 1e-4f;
    }));
}

TEST_CASE("the bridges are the ground route: every spawn and loot point is on a deck, a kart driven from each dock "
          "across its bridge reaches the hub, and one driven beside the bridge stops at the dock's rail (M7)")
{
    const ArenaDef a = skyDocks();
    for (const SpawnPoint& s : a.spawns) {
        CAPTURE(s.ground);
        CHECK((kHub.holds(s.ground) || dockAt(s.ground).has_value()));
    }
    for (const Vec3 p : a.lootPoints) {
        CAPTURE(p);
        CHECK((kHub.holds(p) || dockAt(p).has_value()));
    }
    for (const sky::Dock d : sky::kDocks) {
        CAPTURE(static_cast<int>(d));
        // From the dock's middle, down its axis to the bridge (local yaw pi faces the hub).
        const Drive across = driveFrom(d, {0.0f, 0.0f, 33.0f}, kPi, 240);
        CHECK(across.reachedHub);
        CHECK(across.lowestY > ride() - 0.3f);
        // 1.5 m to the side of the bridge (FX4: 5 m half width) and its rails: the rail on the dock's near end (M7)
        // stops it, on the dock.
        const Drive beside = driveFrom(d, {-(sky::kBridgeHalfWidth + 1.5f), 0.0f, 33.0f}, kPi, 240);
        CHECK_FALSE(beside.reachedHub);
        CHECK(beside.lowestY > ride() - 0.3f);
    }
}

TEST_CASE("each pad's launch, from the pad's centre at rest, lands on the next dock clockwise within 2.5 s "
          "(ballistic: the handling's gravity, no drag)")
{
    const ArenaDef a = skyDocks();
    const float g = HandlingDef{}.gravity;
    REQUIRE(a.features.pads.size() == 2);
    for (const JumpPad& pad : a.features.pads) {
        const Vec3 start{0.5f * (pad.min.x + pad.max.x), ride(), 0.5f * (pad.min.z + pad.max.z)};
        CAPTURE(start);
        CHECK(pad.min.y <= ride());
        CHECK(pad.max.y > ride());
        const std::optional<sky::Dock> from = dockAt(start);
        REQUIRE(from.has_value());
        const auto to = static_cast<sky::Dock>((static_cast<int>(*from) + 1) % 4); // north to east, south to west
        REQUIRE(pad.launch.y > 0.0f);
        const float t = 2.0f * pad.launch.y / g; // back at ride height over a deck at y 0
        const Vec3 landing = start + Vec3{pad.launch.x * t, 0.0f, pad.launch.z * t};
        CAPTURE(landing);
        CHECK(t <= 2.5f);
        CHECK(dockRect(to).holds(landing, 2.0f));

        // And in the sim, drag and all: a kart on the pad's centre, heading along the launch, given the launch (what
        // the pad does, D5), touches down on that dock too.
        Simulation sim(docksWorld(), HandlingDef{}, 1);
        KartState& k = sim.state().karts[0];
        placeKart(k, sim.handling(), start, std::atan2(pad.launch.x, pad.launch.z), 0.0f);
        k.velocity = pad.launch;
        Inputs inputs{};
        EventBuffer events;
        bool flew = false, landed = false;
        for (int tick = 0; tick < 180 && !landed; ++tick) {
            events.clear();
            sim.step(inputs, events);
            const bool grounded = (k.flags & kGrounded) != 0;
            flew = flew || !grounded;
            landed = flew && grounded;
        }
        CAPTURE(k.position);
        CHECK(landed);
        CHECK(dockRect(to).holds(k.position, 2.0f));
    }
    // N to E and S to W (D8). FX6: each pad 1.5 m clear of its dock's bridge mouth (x within +-kBridgeHalfWidth).
    for (const JumpPad& pad : a.features.pads) {
        CHECK(pad.min.x * pad.max.x > 0.0f);
        CHECK(std::min(std::fabs(pad.min.x), std::fabs(pad.max.x)) >= sky::kBridgeHalfWidth + 1.5f);
    }
    CHECK(dockAt(a.features.pads[0].min + Vec3{0.1f, 0.0f, 0.1f}) == sky::Dock::North);
    CHECK(dockAt(a.features.pads[1].min + Vec3{0.1f, 0.0f, 0.1f}) == sky::Dock::South);
}

TEST_CASE("the teleporters stand at the far ends of the west and east docks; each exits on the floor of the other, "
          "at least 4 m from its partner's box, facing the hub")
{
    const ArenaDef a = skyDocks();
    REQUIRE(a.features.teleporters.size() == 2);
    const auto world = docksWorld();
    for (std::size_t i = 0; i < 2; ++i) {
        const Teleporter& t = a.features.teleporters[i];
        const Teleporter& partner = a.features.teleporters[1 - i];
        CAPTURE(i);
        const Vec3 centre = 0.5f * (t.min + t.max);
        const std::optional<sky::Dock> from = dockAt(centre);
        REQUIRE(from.has_value());
        CHECK((*from == sky::Dock::West || *from == sky::Dock::East));
        CHECK(std::fabs(std::fabs(centre.x) - sky::kDockFar) < 6.0f); // its far end
        CHECK(t.min.y <= ride());
        CHECK(t.max.y > ride());
        // On the floor: a cast down from 2 m above meets a surface facing up within 2.5 m.
        HitList hits;
        const kr::core::ScopedSimFpState fpState; // castSphere asserts the sim's FP state (caught under ASan)
        world->castSphere(0.05f, t.exitGround + Vec3{0.0f, 2.0f, 0.0f}, {0.0f, -4.5f, 0.0f}, hits);
        CHECK(std::any_of(hits.hits.begin(), hits.hits.begin() + hits.count,
                          [](const auto& h) { return h.normal.y > 0.5f; }));
        CHECK(dockAt(t.exitGround) == (*from == sky::Dock::West ? sky::Dock::East : sky::Dock::West));
        CHECK(xzDistance(t.exitGround, partner.min, partner.max) >= 4.0f);
        // Facing the hub: its forward (sin yaw, cos yaw) points back towards the origin.
        CHECK(std::sin(t.exitYawRad) * -t.exitGround.x + std::cos(t.exitYawRad) * -t.exitGround.z > 0.0f);
    }
}

TEST_CASE("the void: one box under the whole layout, from the kill height up to y -12")
{
    const ArenaDef a = skyDocks();
    const auto isVoid = [](const HazardBox& h) { return h.kind == HazardKind::Void; };
    REQUIRE(std::count_if(a.features.hazards.begin(), a.features.hazards.end(), isVoid) == 1);
    const HazardBox& v = *std::find_if(a.features.hazards.begin(), a.features.hazards.end(), isVoid);
    CHECK(v.max.y <= sky::kVoidTop);
    CHECK(sky::kVoidTop == -12.0f);
    CHECK(v.min.y <= kEntityKillHeight);
    // Wider than every part by 20 m, and below every part.
    for (const ArenaPart& part : a.parts) {
        const auto* b = std::get_if<BoxPart>(&part);
        REQUIRE(b != nullptr);
        CHECK(b->center.x - b->halfExtents.x >= v.min.x + 20.0f);
        CHECK(b->center.x + b->halfExtents.x <= v.max.x - 20.0f);
        CHECK(b->center.z - b->halfExtents.z >= v.min.z + 20.0f);
        CHECK(b->center.z + b->halfExtents.z <= v.max.z - 20.0f);
        CHECK(b->center.y - b->halfExtents.y > v.max.y);
    }
}

TEST_CASE("a kart bumped off an open dock edge is wrecked by the void, credited to its bumper inside the 3 s window")
{
    MatchRules rules;
    rules.combat = true;
    Simulation sim(docksWorld(), HandlingDef{}, 1, rules);
    const ArenaDef a = skyDocks();
    placeKart(sim.state().karts[1], sim.handling(), a.spawns[1].ground + Vec3{0.0f, ride(), 0.0f}, a.spawns[1].yawRad,
              0.0f);
    // Seat 0, 1.5 m from the north dock's east edge, rolling at 4 m/s towards it with no throttle, just bumped by seat
    // 1 (as a bump's entry leaves it).
    KartState& k = sim.state().karts[0];
    placeKart(k, sim.handling(), sky::onDock(sky::Dock::North, {sky::kDockHalfWidth - 1.5f, ride(), 40.0f}), kHalfPi,
              4.0f);
    k.lastAttacker = 1;
    k.lastAttackTick = sim.state().tick;
    const Tick bumped = sim.state().tick;

    Inputs inputs{};
    EventBuffer events;
    std::optional<SimEvent> wreck;
    while (!wreck && sim.state().tick - bumped <= rules.attackCreditTicks + 60u) {
        events.clear();
        sim.step(inputs, events);
        for (const SimEvent& e : events.view()) {
            if (e.kind == EventKind::KartWrecked && e.seatA == 0) {
                wreck = e;
            }
        }
    }
    REQUIRE(wreck.has_value());
    MESSAGE("bump to void wreck: " << (wreck->tick - bumped) << " ticks");
    CHECK(wreck->reserved == static_cast<uint8_t>(DamageCause::Void));
    CHECK(wreck->seatB == 1);
    CHECK(wreck->tick - bumped <= rules.attackCreditTicks);
}

TEST_CASE("props: at most 400 and 6 kinds, none within 1.5 m of a spawn or a loot point, and one at deck level "
          "stands on a raised box")
{
    const ArenaDef a = skyDocks();
    REQUIRE_FALSE(a.props.empty());
    CHECK(a.props.size() <= 400);
    const auto xzFar = [](Vec3 p, Vec3 q) {
        const float dx = p.x - q.x, dz = p.z - q.z;
        return dx * dx + dz * dz >= 1.5f * 1.5f;
    };
    for (std::size_t i = 0; i < a.props.size(); ++i) {
        const PropPlacement& prop = a.props[i];
        CAPTURE(i);
        CHECK(static_cast<int>(prop.kind) < static_cast<int>(PropKind::Count));
        CHECK(prop.scale > 0.0f);
        for (const SpawnPoint& s : a.spawns) {
            CHECK(xzFar(prop.ground, s.ground));
        }
        for (const Vec3 p : a.lootPoints) {
            CHECK(xzFar(prop.ground, p));
        }
        if (prop.ground.y > -0.5f) { // at deck level or above: on a plinth or a cargo block that karts meet
            CHECK(std::any_of(a.parts.begin(), a.parts.end(), [&](const ArenaPart& part) {
                const auto* b = std::get_if<BoxPart>(&part);
                return b != nullptr && b->center.y + b->halfExtents.y >= 0.5f &&
                       XzRect{b->center.x - b->halfExtents.x, b->center.z - b->halfExtents.z,
                              b->center.x + b->halfExtents.x, b->center.z + b->halfExtents.z}
                           .holds(prop.ground);
            }));
        }
    }
}
} // TEST_SUITE("sim/sky-docks")
