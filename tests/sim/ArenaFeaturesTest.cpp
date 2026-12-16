// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M6 Task 3: the arena's features in the step (D4-D6) on a small arena built here: a floor, one lava box, one jump pad
// and one teleporter pair, around the proving grounds' open-site centre so that S1's scripted drivers herd across them.
// Most cases compare against a twin world with no features: until a feature acts, the two runs are the same bytes.
#include "sim/world/ArenaFeatures.hpp"

#include "core/MathUtil.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/StateCodec.hpp"
#include "sim/Step.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/tools/ScriptedDriver.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <memory>
#include <vector>

using namespace kr::sim;
using kr::core::Vec3;
using kr::test::KartInputs;

namespace {

const HazardBox kLava{{-106.0f, -1.0f, -6.0f}, {-100.0f, 3.0f, 2.0f}, HazardKind::Lava};
const JumpPad kPad{{-134.0f, -0.5f, -2.0f}, {-130.0f, 2.0f, 2.0f}, {0.0f, 10.0f, 6.0f}};
// Each sends a kart out of the far side of the other, facing away from it. All are large, so that the scripted drivers
// of the last case cross them.
const Teleporter kNorthGate{{-128.0f, -0.5f, 10.0f}, {-112.0f, 3.0f, 14.0f}, {-120.0f, 0.0f, -20.0f}, kr::core::kPi};
const Teleporter kSouthGate{{-128.0f, -0.5f, -14.0f}, {-112.0f, 3.0f, -10.0f}, {-120.0f, 0.0f, 20.0f}, 0.0f};

// An 80 m floor around the open-site centre, with the proving grounds' spawns, and the features above or none.
[[nodiscard]] ArenaDef testArena(bool withFeatures)
{
    ArenaDef a;
    a.name = "features-test";
    a.parts.emplace_back(BoxPart{{-120.0f, -0.5f, 0.0f}, {40.0f, 0.5f, 40.0f}});
    a.spawns = provingGrounds().spawns;
    if (withFeatures) {
        a.features = {{kLava}, {kPad}, {kNorthGate, kSouthGate}};
    }
    return a;
}

// Built once per thread, as SimHarness's proving grounds are.
[[nodiscard]] std::shared_ptr<const PhysicsWorld> world(bool withFeatures)
{
    thread_local const auto with = std::make_shared<const PhysicsWorld>(testArena(true), HandlingDef{});
    thread_local const auto without = std::make_shared<const PhysicsWorld>(testArena(false), HandlingDef{});
    return withFeatures ? with : without;
}

[[nodiscard]] MatchRules rulesWith(bool combat)
{
    MatchRules rules;
    rules.combat = combat;
    return rules;
}

// A feature's box holds p (min inclusive, max exclusive).
template <typename Feature> [[nodiscard]] bool inBoxOf(const Feature& f, Vec3 p)
{
    return inBox(f.min, f.max, p);
}

[[nodiscard]] bool sameBytes(const KartState& a, const KartState& b)
{
    return std::memcmp(&a, &b, sizeof a) == 0;
}

[[nodiscard]] Vec3 aboveGround(Vec3 ground, const HandlingDef& h)
{
    return ground + Vec3{0.0f, rideHeight(h), 0.0f};
}

// The same start in the world with the features and in its twin without them.
struct Twins {
    explicit Twins(bool combat)
        : real(world(true), HandlingDef{}, 1, rulesWith(combat)),
          twin(world(false), HandlingDef{}, 1, rulesWith(combat))
    {
    }
    template <typename F> void setUp(F f)
    {
        f(real.state());
        f(twin.state());
    }
    void step(const KartInputs& inputs = {})
    {
        realEvents.clear();
        twinEvents.clear();
        real.step(inputs, realEvents);
        twin.step(inputs, twinEvents);
    }
    Simulation real, twin;
    EventBuffer realEvents, twinEvents;
};

} // namespace

TEST_CASE("lava (D4) with combat on: a kart driven in is wrecked that tick, cause Void, credited to a bumper within "
          "3 s, else -1 to the victim")
{
    for (const bool bumped : {false, true}) {
        CAPTURE(bumped);
        Twins t(true);
        t.setUp([&](WorldState& w) {
            placeKart(w.karts[0], HandlingDef{}, aboveGround({-116.0f, 0.0f, 0.0f}, HandlingDef{}), kr::core::kHalfPi,
                      10.0f); // facing east, at the lava
            placeAtSpawn(w.karts[1], HandlingDef{}, provingGrounds().spawns[4]);
            w.match.seats[0].score = 1;
            if (bumped) {
                w.karts[0].lastAttacker = 1;
                w.karts[0].lastAttackTick = 0;
            }
        });
        KartInputs inputs{};
        inputs[0].throttle = 127;
        bool wrecked = false;
        for (int tick = 0; tick < 120 && !wrecked; ++tick) {
            t.step(inputs);
            const KartState& k = t.real.state().karts[0];
            const bool inLava = inBoxOf(kLava, t.twin.state().karts[0].position);
            wrecked = k.life == LifeState::Wrecked;
            REQUIRE(wrecked == inLava); // the first tick its centre is in the lava, and not before
        }
        REQUIRE(wrecked);
        REQUIRE(t.realEvents.count == 1);
        const SimEvent& e = t.realEvents.items[0];
        CHECK(e.kind == EventKind::KartWrecked);
        CHECK(e.seatA == 0);
        CHECK(e.reserved == static_cast<uint8_t>(DamageCause::Void));
        if (bumped) {
            CHECK(e.seatB == 1);
            CHECK(t.real.state().match.seats[1].score == 1);
            CHECK(t.real.state().match.seats[0].score == 1);
        } else {
            CHECK(e.seatB == kNoSeat);
            CHECK(t.real.state().match.seats[0].score == 0);
        }
    }
}

TEST_CASE("lava (D4) with combat off: a kart driven in is put back on its seat's spawn that tick, with no event")
{
    Twins t(false);
    t.setUp([](WorldState& w) {
        placeKart(w.karts[0], HandlingDef{}, aboveGround({-116.0f, 0.0f, 0.0f}, HandlingDef{}), kr::core::kHalfPi,
                  10.0f);
    });
    KartInputs inputs{};
    inputs[0].throttle = 127;
    bool replaced = false;
    for (int tick = 0; tick < 120 && !replaced; ++tick) {
        t.step(inputs);
        replaced =
            t.real.state().karts[0].position == aboveGround(provingGrounds().spawns[0].ground, t.real.handling());
        REQUIRE(replaced == inBoxOf(kLava, t.twin.state().karts[0].position));
        CHECK(t.realEvents.count == 0);
    }
    REQUIRE(replaced);
    CHECK(t.real.state().karts[0].life == LifeState::Driving);
}

TEST_CASE(
    "a jump pad (D5): a grounded kart on it leaves with velocity == launch; an airborne kart over it is untouched")
{
    for (const bool combat : {false, true}) {
        CAPTURE(combat);
        {
            Twins t(combat);
            t.setUp([](WorldState& w) {
                placeKart(w.karts[0], HandlingDef{}, aboveGround({-132.0f, 0.0f, 0.0f}, HandlingDef{}), 0.0f, 0.0f);
            });
            t.step();
            const KartState& k = t.real.state().karts[0];
            REQUIRE((t.twin.state().karts[0].flags & kGrounded) != 0);
            CHECK(k.velocity == kPad.launch);
            CHECK(t.realEvents.count == 0);
            float highest = k.position.y;
            for (int tick = 0; tick < 30; ++tick) {
                t.step();
                highest = std::max(highest, t.real.state().karts[0].position.y);
            }
            CHECK(highest > 2.0f); // it flew: the top of the pad's box, well above ride height
        }
        {
            Twins t(combat);
            t.setUp([](WorldState& w) { placeKart(w.karts[0], HandlingDef{}, {-132.0f, 1.8f, 0.0f}, 0.0f, 0.0f); });
            t.step();
            const KartState& k = t.real.state().karts[0];
            REQUIRE((k.flags & kGrounded) == 0);
            REQUIRE(inBoxOf(kPad, k.position));
            CHECK(sameBytes(k, t.twin.state().karts[0]));
        }
    }
}

TEST_CASE("a teleporter (D6): to the exit at ride height, facing its yaw, with the planar speed, health, weapon and "
          "timers kept; it does not send the kart back")
{
    for (const bool combat : {false, true}) {
        CAPTURE(combat);
        Twins t(combat);
        t.setUp([](WorldState& w) {
            KartState& k = w.karts[0];
            placeKart(k, HandlingDef{}, aboveGround({-120.0f, 0.0f, 12.0f}, HandlingDef{}), 0.3f, 10.0f, 30);
            k.velocity.y = -1.0f;                   // a vertical part, which the teleport drops
            k.angularVelocity = {0.2f, 1.0f, 0.1f}; // and a spin, which it drops too
            k.health = 70;
            k.weapon = static_cast<uint8_t>(WeaponKind::TriRockets);
            k.ammo = 2;
            k.invulnTicks = 50;
            k.weaponCooldown = 5;
        });
        t.step();
        const KartState& k = t.real.state().karts[0];
        const KartState& twin = t.twin.state().karts[0];
        REQUIRE(inBoxOf(kNorthGate, twin.position));
        CHECK(t.realEvents.count == 0);

        CHECK(k.position == aboveGround(kNorthGate.exitGround, t.real.handling()));
        // The exit's yaw is pi: the kart faces south (-z), level, and drives south at the speed it had.
        const Vec3 forward = kr::core::rotate(k.orientation, Vec3{0.0f, 0.0f, 1.0f});
        const Vec3 up = kr::core::rotate(k.orientation, Vec3{0.0f, 1.0f, 0.0f});
        CHECK(kr::core::length(forward - Vec3{0.0f, 0.0f, -1.0f}) < 1e-6f);
        CHECK(kr::core::length(up - Vec3{0.0f, 1.0f, 0.0f}) < 1e-6f);
        const float speed = kr::test::planarSpeed(twin);
        REQUIRE(speed > 9.0f);
        CHECK(kr::core::length(k.velocity - Vec3{0.0f, 0.0f, -speed}) < 1e-4f);
        CHECK(k.velocity.y == 0.0f);
        CHECK(k.angularVelocity == Vec3{});
        // Everything else is as the twin left it: health, weapon, ammo, timers, wheels and flags.
        KartState rest = k;
        rest.position = twin.position;
        rest.orientation = twin.orientation;
        rest.velocity = twin.velocity;
        rest.angularVelocity = twin.angularVelocity;
        CHECK(sameBytes(rest, twin));

        // The exit is outside both gates and faces away from the south one: the kart drives on south of it, and never
        // goes back north.
        for (int tick = 0; tick < 60; ++tick) {
            t.step();
            REQUIRE(t.real.state().karts[0].position.z < kSouthGate.min.z);
        }
    }
}

namespace {

struct FeatureRun {
    std::vector<uint64_t> hashes; // hashWorld after each tick
    int teleports = 0;            // ticks that ended with a kart on a gate's exit
    int wrecks = 0;               // KartWrecked events: lava or the void, as nothing fires
};

// 600 ticks, combat on, four karts on the first four spawns driven by S1's scripted drivers, which herd them across
// the features. Its own world, built on the calling thread under that thread's MXCSR.
[[nodiscard]] FeatureRun runFeatureMatch()
{
    const auto w = std::make_shared<const PhysicsWorld>(testArena(true), HandlingDef{});
    Simulation sim(w, HandlingDef{}, 7, rulesWith(true));
    std::vector<ScriptedDriver> drivers;
    for (uint8_t seat = 0; seat < 4; ++seat) {
        placeAtSpawn(sim.state().karts[seat], sim.handling(), w->spawns()[seat]);
        drivers.push_back(mixedDriverFor(seat, Site::Open));
    }
    const Vec3 exits[] = {aboveGround(kNorthGate.exitGround, sim.handling()),
                          aboveGround(kSouthGate.exitGround, sim.handling())};
    FeatureRun run;
    EventBuffer events;
    for (int tick = 0; tick < 600; ++tick) {
        KartInputs inputs{};
        for (uint8_t seat = 0; seat < 4; ++seat) {
            inputs[seat] = drivers[seat].think(sim.state(), seat, sim.state().tick);
        }
        events.clear();
        sim.step(inputs, events);
        run.hashes.push_back(hashWorld(sim.state()));
        for (const KartState& k : sim.state().karts) {
            run.teleports += (k.active != 0 && (k.position == exits[0] || k.position == exits[1])) ? 1 : 0;
        }
        for (const SimEvent& e : events.view()) {
            run.wrecks += e.kind == EventKind::KartWrecked ? 1 : 0;
        }
    }
    return run;
}

} // namespace

TEST_CASE("the features are deterministic: two runs agree tick by tick, and a hostile MXCSR changes nothing")
{
    const FeatureRun first = kr::test::onThreadWithMxcsr(kr::test::kCleanMxcsr, runFeatureMatch);
    const FeatureRun second = kr::test::onThreadWithMxcsr(kr::test::kCleanMxcsr, runFeatureMatch);
    const FeatureRun hostile = kr::test::onThreadWithMxcsr(kr::test::kHostileMxcsr, runFeatureMatch);
    REQUIRE(first.hashes.size() == 600);
    CHECK(first.hashes == second.hashes);
    CHECK(first.hashes == hostile.hashes);
    MESSAGE("teleports: " << first.teleports << ", wrecks: " << first.wrecks);
    CHECK(first.teleports > 0); // the run crosses the features, so the hashes above cover them
}
