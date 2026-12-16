// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The bots' combat decisions (M4 Task 4; D10, D11): targets, boxes, the Tri-Rocket aim, ADR-006's fire rules for M3's
// four weapons, and the fire debounce. Hand-built worlds and hand-filled Sights only: no navmesh and no step. Every
// pose is plannedPose's, 12 ticks on, as the brain's will be.
//
// M6 Task 14 adds the four new weapons' rules, the same way, and then, at the end, the brain's new choices on Proving
// Grounds' real graph and short runs in the real simulation under v1MatchRules (BotRig; no server, no wire).
#include "bots/BotCombat.hpp"

#include "bots/BotBrain.hpp"
#include "bots/BotPose.hpp"
#include "bots/BotRandom.hpp"
#include "bots/BotRig.hpp"
#include "bots/BotSkill.hpp"
#include "core/Vec3.hpp"
#include "game/app/FireEdges.hpp"
#include "net/model/InputPipeline.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/tools/BotHook.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/EntityState.hpp"
#include "sim/world/ProvingGrounds.hpp"
#include "support/MathTestSupport.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <initializer_list>
#include <limits>
#include <memory>
#include <numbers>
#include <span>
#include <utility>
#include <vector>

using namespace kr;
using namespace kr::bots;
using core::Vec3;
using sim::BotLevel;
using sim::WeaponKind;
using test::nearlyEqual;

namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kY = 0.6f; // about the ride height: only the plane matters here

const BotSkillDef& easy()
{
    return botSkill(BotLevel::Easy);
}
const BotSkillDef& normal()
{
    return botSkill(BotLevel::Normal);
}
const BotSkillDef& hard()
{
    return botSkill(BotLevel::Hard);
}

// No karts, at tick 600, so that a box's ready tick can lie on either side of the state's.
sim::WorldState world()
{
    sim::WorldState w = sim::emptyWorld(1);
    w.tick = 600;
    return w;
}

// A live kart at (x, kY, z), facing yaw (0 is +z, pi/2 is +x), moving along its forward at speed.
sim::KartState& put(sim::WorldState& w, uint8_t seat, float x, float z, float yawRad = 0.0f, float speed = 0.0f)
{
    sim::placeKart(w.karts.at(seat), sim::HandlingDef{}, {x, kY, z}, yawRad, speed);
    return w.karts.at(seat);
}

// d m from the origin, deg degrees off +z towards +x (libm is allowed in a test).
Vec3 offAxis(float d, float deg)
{
    const double a = static_cast<double>(deg) * std::numbers::pi / 180.0;
    return {d * static_cast<float>(std::sin(a)), kY, d * static_cast<float>(std::cos(a))};
}

void arm(sim::KartState& k, WeaponKind kind)
{
    k.weapon = static_cast<uint8_t>(kind);
    k.ammo = sim::weaponDef(kind).ammo;
    k.weaponCooldown = 0;
}

// Every seat at +inf (none) but the ones given; every line clear unless said.
Sight sight(std::initializer_list<std::pair<uint8_t, float>> distances, uint8_t clear = 0xFF)
{
    Sight s;
    s.distance.fill(kInf);
    for (const auto& [seat, d] : distances) {
        s.distance.at(seat) = d;
    }
    s.clear = clear;
    return s;
}

Vec3 planned(const sim::WorldState& w, uint8_t seat)
{
    return plannedPose(w.karts.at(seat)).position;
}

Vec3 planar(Vec3 v)
{
    return {v.x, 0.0f, v.z};
}

// The closest, in the plane, that the analytic Tri-Rocket comes to the target: the kart faces `aim` from its planned
// pose at the press, the rocket rides the muzzle 1.5 m ahead through the 6-tick wind-up, then flies at 35 m/s (or
// `speed`: the Frost Blaster's 45) along that heading plus the kart's velocity, and the target goes on at its own
// velocity. Sampled every millisecond for 2 s.
float rocketMiss(const sim::KartState& me, const sim::KartState& target, Vec3 aim, float speed = 35.0f)
{
    const PlannedPose pm = plannedPose(me), pt = plannedPose(target);
    const Vec3 d = core::normalized(planar(aim - pm.position));
    const float windup = 6.0f * sim::kDt;
    float best = kInf;
    for (int i = 0; i <= 2000; ++i) {
        const float s = static_cast<float>(i) * 0.001f; // since the press
        if (s < windup) {
            continue;
        }
        const Vec3 rocket = pm.position + me.velocity * s + d * (1.5f + speed * (s - windup));
        const Vec3 victim = pt.position + target.velocity * s;
        best = std::fmin(best, core::length(planar(rocket - victim)));
    }
    return best;
}

constexpr uint8_t kPress = sim::kFireHeld | sim::kFirePressed;

// --- M6 Task 14's helpers ---

constexpr float kPi = std::numbers::pi_v<float>;
constexpr std::array<WeaponKind, 8> kAllWeapons{WeaponKind::Stinger,   WeaponKind::TriRockets, WeaponKind::PocketMines,
                                                WeaponKind::SpikeRing, WeaponKind::Boomer,     WeaponKind::FrostBlaster,
                                                WeaponKind::Overdrive, WeaponKind::Sentry};
constexpr std::array<WeaponKind, 4> kNewWeapons{WeaponKind::Boomer, WeaponKind::FrostBlaster, WeaponKind::Overdrive,
                                                WeaponKind::Sentry};

// Overdrive on (M6 D14): pressed, so ammo 0, and its cooldown running for `ticks` more.
void overdriveOn(sim::KartState& k, uint16_t ticks = 200)
{
    k.weapon = static_cast<uint8_t>(WeaponKind::Overdrive);
    k.ammo = 0;
    k.weaponCooldown = ticks;
}

// A live kart on the ground at `ground` (the brain's and the rig's scenes), facing yaw, moving along its forward.
sim::KartState& putOn(sim::WorldState& w, uint8_t seat, Vec3 ground, float yawRad = 0.0f, float speed = 0.0f)
{
    const sim::HandlingDef h;
    sim::placeKart(w.karts.at(seat), h, ground + Vec3{0.0f, sim::rideHeight(h), 0.0f}, yawRad, speed);
    return w.karts.at(seat);
}

// A brain for `seat` on Proving Grounds' graph, every seat a bot, v1's rules.
std::unique_ptr<BotBrain> brain(uint8_t seat, BotLevel level = BotLevel::Normal)
{
    const sim::ArenaDef arena = sim::provingGrounds();
    sim::BotRequest r;
    r.arena = &arena;
    r.rules = sim::v1MatchRules();
    r.seat = seat;
    r.botMask = 0xFF;
    r.level = level;
    return std::make_unique<BotBrain>(test::provingGroundsNav(), r);
}

// What the server asks of a brain from one state: the 12 start-up plans, then the plan 12 ticks on.
void planFrom(BotBrain& b, const sim::WorldState& w, uint8_t seat)
{
    for (int ahead = 0; ahead <= kPlanAheadTicks; ++ahead) {
        static_cast<void>(b.think(w, seat, w.tick + static_cast<sim::Tick>(ahead)));
    }
}

// An enemy turret of `owner`, resting on the floor at ground point `at`.
void turret(sim::WorldState& w, uint8_t owner, Vec3 at)
{
    sim::EntityState& e = w.entities.at(w.entityCount++);
    e.position = at + Vec3{0.0f, sim::kindDef(sim::EntityKind::Sentry).radius, 0.0f};
    e.kind = sim::EntityKind::Sentry;
    e.ownerSeat = owner;
    e.ticksLeft = 500;
    e.flags = sim::kEntityResting;
}

Vec3 flat(Vec3 v)
{
    return {v.x, 0.0f, v.z};
}

// A one-bot scene in the real simulation under v1's rules: seat 0 a bot of `level`, the other seats idle.
struct Scene {
    test::BotRig rig{sim::v1MatchRules()};
    std::vector<sim::SimEvent> events;

    void bot(Vec3 ground, float yaw, BotLevel level)
    {
        rig.place(0, ground, yaw);
        rig.setDriver(0, test::makeBot(0, level, 0x01, sim::v1MatchRules()));
    }
    // Runs until `done` holds or `ticks` pass; the tick it held on, or -1.
    template <typename Done> int runUntil(int ticks, Done done)
    {
        for (int i = 0; i < ticks; ++i) {
            rig.run(1, [this](const sim::WorldState&, std::span<const sim::SimEvent> e) {
                events.insert(events.end(), e.begin(), e.end());
            });
            if (done(rig.state())) {
                return i;
            }
        }
        return -1;
    }
    [[nodiscard]] int wrecks(uint8_t victim, uint8_t by, sim::DamageCause cause) const
    {
        return static_cast<int>(std::count_if(events.begin(), events.end(), [&](const sim::SimEvent& e) {
            return e.kind == sim::EventKind::KartWrecked && e.seatA == victim && e.seatB == by &&
                   e.reserved == static_cast<uint8_t>(cause);
        }));
    }
};

} // namespace

TEST_SUITE("bots/combat") {

// --- chooseTarget (D10) ----------------------------------------------------------------------------------------------

TEST_CASE("chooseTarget takes the live enemy with the least Sight distance, the lower seat on a tie")
{
    sim::WorldState w = world();
    for (uint8_t seat = 0; seat < 4; ++seat) {
        put(w, seat, 10.0f * seat, 0.0f);
    }
    CHECK(chooseTarget(w, 0, 0xFF, sight({{1, 30.0f}, {2, 20.0f}, {3, 25.0f}}), normal(), sim::kNoSeat) == 2);
    CHECK(chooseTarget(w, 0, 0xFF, sight({{1, 30.0f}, {2, 20.0f}, {3, 20.0f}}), normal(), sim::kNoSeat) == 2);
    CHECK(chooseTarget(w, 0, 0xFF, sight({{1, 20.0f}, {2, 20.0f}, {3, 20.0f}}), normal(), sim::kNoSeat) == 1);
    // Sight's distance is the measure, not where the karts stand.
    CHECK(chooseTarget(w, 3, 0xFF, sight({{0, 5.0f}, {1, 50.0f}, {2, 60.0f}}), normal(), sim::kNoSeat) == 0);
}

TEST_CASE("chooseTarget excludes a wrecked or inactive seat, itself, and a seat with no distance")
{
    sim::WorldState w = world();
    put(w, 0, 0.0f, 0.0f);
    put(w, 1, 5.0f, 0.0f).life = sim::LifeState::Wrecked;
    put(w, 3, 40.0f, 0.0f);
    put(w, 4, 50.0f, 0.0f);
    // Seat 2 is inactive but has a distance; seat 4 is live with none (unreachable and out of sight).
    const Sight s = sight({{0, 0.0f}, {1, 5.0f}, {2, 6.0f}, {3, 40.0f}});
    CHECK(chooseTarget(w, 0, 0xFF, s, normal(), sim::kNoSeat) == 3);
    CHECK(chooseTarget(w, 0, 0xFF, sight({{1, 5.0f}, {2, 6.0f}}), normal(), sim::kNoSeat) == sim::kNoSeat);
}

TEST_CASE("chooseTarget keeps the current target unless another is at least 25% nearer")
{
    sim::WorldState w = world();
    for (uint8_t seat = 0; seat < 3; ++seat) {
        put(w, seat, 10.0f * seat, 0.0f);
    }
    CHECK(chooseTarget(w, 0, 0xFF, sight({{1, 20.0f}, {2, 15.1f}}), normal(), 1) == 1);
    CHECK(chooseTarget(w, 0, 0xFF, sight({{1, 20.0f}, {2, 15.0f}}), normal(), 1) == 2);
    CHECK(chooseTarget(w, 0, 0xFF, sight({{1, 20.0f}, {2, 15.1f}}), normal(), sim::kNoSeat) == 2);
    // A current target that is no longer a candidate is dropped.
    w.karts[1].life = sim::LifeState::Wrecked;
    CHECK(chooseTarget(w, 0, 0xFF, sight({{1, 20.0f}, {2, 19.0f}}), normal(), 1) == 2);
    CHECK(chooseTarget(w, 0, 0xFF, sight({{2, 19.0f}}), normal(), 0) == 2); // nor is a "current" that is me
}

TEST_CASE("easy spares a human while a bot enemy is a candidate, and takes the human when none is")
{
    sim::WorldState w = world();
    for (uint8_t seat = 0; seat < 3; ++seat) {
        put(w, seat, 10.0f * seat, 0.0f);
    }
    const uint8_t botMask = 0b101; // seats 0 and 2 are bots; seat 1 is a human
    const Sight s = sight({{1, 5.0f}, {2, 30.0f}});
    CHECK(easy().sparesHumans);
    CHECK(chooseTarget(w, 0, botMask, s, easy(), sim::kNoSeat) == 2);
    CHECK(chooseTarget(w, 0, botMask, s, easy(), 1) == 2); // even a human it already chases
    CHECK(chooseTarget(w, 0, botMask, s, normal(), sim::kNoSeat) == 1);
    // A bot that is out of reach is no candidate, so it spares no one.
    CHECK(chooseTarget(w, 0, botMask, sight({{1, 5.0f}}), easy(), sim::kNoSeat) == 1);
    w.karts[2].life = sim::LifeState::Wrecked;
    CHECK(chooseTarget(w, 0, botMask, s, easy(), sim::kNoSeat) == 1);
}

TEST_CASE("chooseTarget gives kNoSeat with no enemy at all")
{
    sim::WorldState w = world();
    put(w, 0, 0.0f, 0.0f);
    CHECK(chooseTarget(w, 0, 0x01, sight({{0, 0.0f}}), normal(), sim::kNoSeat) == sim::kNoSeat);
    CHECK(chooseTarget(w, 0, 0x01, sight({{0, 0.0f}}), normal(), 3) == sim::kNoSeat);
}

// --- chooseBox (D10) -------------------------------------------------------------------------------------------------

TEST_CASE("chooseBox takes the nearest ready box by the given distances; equal ones go to the straight line, then the "
          "index")
{
    sim::WorldState w = world();
    put(w, 0, 0.0f, 0.0f);
    const std::array<Vec3, 3> points{Vec3{0.0f, 0.0f, 30.0f}, Vec3{0.0f, 0.0f, -10.0f}, Vec3{8.0f, 0.0f, 0.0f}};
    CHECK(chooseBox(w, 0, points, std::array{50.0f, 30.0f, 40.0f}) == 1);
    CHECK(chooseBox(w, 0, points, std::array{40.0f, 30.0f, 30.0f}) == 2); // 30 each: box 2 is 8 m away in line, 1 is 10
    const std::array<Vec3, 3> same{Vec3{0.0f, 0.0f, 10.0f}, Vec3{0.0f, 0.0f, -10.0f}, Vec3{10.0f, 0.0f, 0.0f}};
    CHECK(chooseBox(w, 0, same, std::array{30.0f, 30.0f, 30.0f}) == 0);
    CHECK(chooseBox(w, 0, same, std::array{kInf, 30.0f, 30.0f}) == 1); // +inf is unreachable
    // More points than distances: only those with a distance count.
    CHECK(chooseBox(w, 0, points, std::array{50.0f}) == 0);
}

TEST_CASE("chooseBox skips a box that is not ready, read with lootReady")
{
    sim::WorldState w = world();
    put(w, 0, 0.0f, 0.0f);
    const std::array<Vec3, 2> points{Vec3{0.0f, 0.0f, 10.0f}, Vec3{0.0f, 0.0f, 40.0f}};
    const std::array<float, 2> d{10.0f, 40.0f};
    w.match.lootReadyTick[0] = w.tick + 100;
    CHECK(chooseBox(w, 0, points, d) == 1);
    w.match.lootReadyTick[0] = w.tick; // ready again this tick, not yet written back to 0
    CHECK(chooseBox(w, 0, points, d) == 0);
}

TEST_CASE("chooseBox skips a box that a live unarmed enemy is nearer to; an armed or wrecked one does not block it")
{
    sim::WorldState w = world();
    put(w, 0, 0.0f, 0.0f);
    const std::array<Vec3, 2> points{Vec3{0.0f, 0.0f, 10.0f}, Vec3{0.0f, 0.0f, -30.0f}};
    const std::array<float, 2> d{10.0f, 30.0f};
    sim::KartState& rival = put(w, 1, 0.0f, 15.0f); // 5 m from box 0, which is 10 m from me
    CHECK(chooseBox(w, 0, points, d) == 1);
    rival.weapon = static_cast<uint8_t>(WeaponKind::TriRockets); // a spent weapon still counts as unarmed
    rival.ammo = 0;
    rival.weaponCooldown = 10;
    CHECK(chooseBox(w, 0, points, d) == 1);
    arm(rival, WeaponKind::Stinger);
    CHECK(chooseBox(w, 0, points, d) == 0);
    arm(rival, WeaponKind::SpikeRing); // on: ammo 0, but it holds the ring for 6 s
    rival.ammo = 0;
    rival.weaponCooldown = 300;
    CHECK(chooseBox(w, 0, points, d) == 0);
    rival.weapon = 0;
    rival.life = sim::LifeState::Wrecked;
    CHECK(chooseBox(w, 0, points, d) == 0);
    // An enemy exactly as near does not block: that box is a fair draw.
    sim::KartState& twin = put(w, 2, 0.0f, 20.0f);
    CHECK(twin.weapon == 0);
    CHECK(chooseBox(w, 0, points, d) == 0);
}

TEST_CASE("chooseBox gives -1 when no box is ready and reachable")
{
    sim::WorldState w = world();
    put(w, 0, 0.0f, 0.0f);
    const std::array<Vec3, 2> points{Vec3{0.0f, 0.0f, 10.0f}, Vec3{0.0f, 0.0f, 40.0f}};
    CHECK(chooseBox(w, 0, points, std::array{kInf, kInf}) == -1);
    w.match.lootReadyTick[0] = w.tick + 1;
    w.match.lootReadyTick[1] = w.tick + 1;
    CHECK(chooseBox(w, 0, points, std::array{10.0f, 40.0f}) == -1);
    CHECK(chooseBox(w, 0, {}, {}) == -1);
}

TEST_CASE("unarmed: no weapon, or a spent one; not a live weapon, nor the Spike Ring while it is on")
{
    sim::WorldState w = world();
    sim::KartState& k = put(w, 0, 0.0f, 0.0f);
    CHECK(unarmed(k));
    arm(k, WeaponKind::PocketMines);
    CHECK_FALSE(unarmed(k));
    k.ammo = 0;
    CHECK(unarmed(k));
    arm(k, WeaponKind::SpikeRing);
    CHECK_FALSE(unarmed(k));
    k.ammo = 0;
    k.weaponCooldown = 1;
    CHECK_FALSE(unarmed(k));
}

// --- rocketAim (D10, D11) --------------------------------------------------------------------------------------------

TEST_CASE("rocketAim at a stationary target is its planned position")
{
    sim::WorldState w = world();
    put(w, 0, 0.0f, 0.0f);
    put(w, 1, 3.0f, 20.0f);
    CHECK(rocketAim(w.karts[0], w.karts[1], normal(), 0.0f) == planned(w, 1));
    CHECK(rocketAim(w.karts[0], w.karts[1], easy(), 0.0f) == planned(w, 1));
}

TEST_CASE("rocketAim leads a target crossing at 10 m/s at 20 m: the analytic rocket passes within 1 m of it")
{
    for (const float mySpeed : {0.0f, 8.0f}) {
        CAPTURE(mySpeed);
        sim::WorldState w = world();
        const sim::KartState& me = put(w, 0, 0.0f, 0.0f, 0.0f, mySpeed);
        // Planned at (0, kY, 20) and on across, along +x.
        const sim::KartState& target = put(w, 1, -2.0f, 20.0f, std::numbers::pi_v<float> / 2.0f, 10.0f);
        for (const BotSkillDef* skill : {&normal(), &hard()}) {
            CHECK(rocketMiss(me, target, rocketAim(me, target, *skill, 0.0f)) <= 1.0f);
        }
        CHECK(rocketMiss(me, target, planned(w, 1)) > 3.0f); // so the lead is what hits
    }
}

TEST_CASE("easy, which does not lead, aims a Tri-Rocket at the target's planned position")
{
    sim::WorldState w = world();
    put(w, 0, 0.0f, 0.0f);
    put(w, 1, -2.0f, 20.0f, std::numbers::pi_v<float> / 2.0f, 10.0f);
    CHECK_FALSE(easy().leadsTarget);
    CHECK(rocketAim(w.karts[0], w.karts[1], easy(), 0.0f) == planned(w, 1));
}

TEST_CASE("rocketAim's sideways error is draw x aimError x distance at most, and the same for the same draw")
{
    sim::WorldState w = world();
    put(w, 0, 0.0f, 0.0f);
    put(w, 1, 0.0f, 20.0f);
    const Vec3 from = planned(w, 0);
    for (const BotSkillDef* skill : {&easy(), &normal(), &hard()}) {
        const Vec3 straight = rocketAim(w.karts[0], w.karts[1], *skill, 0.0f);
        const float dist = core::length(planar(straight - from));
        const Vec3 right{1.0f, 0.0f, 0.0f}; // of an aim along +z
        const Vec3 most = rocketAim(w.karts[0], w.karts[1], *skill, 0.999f) - straight;
        CHECK(nearlyEqual(most, right * (0.999f * skill->aimError * dist), 1e-4f));
        const Vec3 left = rocketAim(w.karts[0], w.karts[1], *skill, -0.5f) - straight;
        CHECK(nearlyEqual(left, right * (-0.5f * skill->aimError * dist), 1e-4f));
        for (sim::Tick tick = 0; tick < 1000; ++tick) {
            const float draw = botUnit(botHash(7, 3, tick, 0xA1));
            const Vec3 a = rocketAim(w.karts[0], w.karts[1], *skill, draw);
            const Vec3 b = rocketAim(w.karts[0], w.karts[1], *skill, draw);
            REQUIRE(a == b);
            REQUIRE(core::length(a - straight) <= skill->aimError * dist * 1.0001f);
        }
    }
}

TEST_CASE("rocketAim falls back to the planned position for a receding target faster than a rocket")
{
    sim::WorldState w = world();
    put(w, 0, 0.0f, 0.0f);
    put(w, 1, 0.0f, 20.0f, 0.0f, 40.0f);
    CHECK(rocketAim(w.karts[0], w.karts[1], hard(), 0.0f) == planned(w, 1));
    // A receding one the rocket can catch is still led.
    put(w, 1, 0.0f, 20.0f, 0.0f, 20.0f);
    CHECK(rocketAim(w.karts[0], w.karts[1], hard(), 0.0f).z > planned(w, 1).z + 5.0f);
}

// --- wantsFire (D11): seat 0 at the origin, facing +z, at rest -------------------------------------------------------

TEST_CASE("Stinger: a full magazine, the target within stingerRange and 30 degrees, in clear line")
{
    sim::WorldState w = world();
    arm(put(w, 0, 0.0f, 0.0f), WeaponKind::Stinger);
    const auto at = [&](Vec3 p) {
        put(w, 1, p.x, p.z);
        return planned(w, 1);
    };
    const Sight s = sight({{1, 15.0f}});
    CHECK(wantsFire(w, 0, 1, s, normal(), at({0.0f, kY, 15.0f})));
    CHECK_FALSE(wantsFire(w, 0, 1, s, normal(), at({0.0f, kY, 25.0f}))); // normal's 22 m
    CHECK(wantsFire(w, 0, 1, s, hard(), at({0.0f, kY, 25.0f})));         // hard's 28 m
    CHECK(wantsFire(w, 0, 1, s, normal(), at(offAxis(15.0f, 28.0f))));
    CHECK_FALSE(wantsFire(w, 0, 1, s, normal(), at(offAxis(15.0f, 32.0f))));
    CHECK_FALSE(wantsFire(w, 0, 1, s, normal(), at(offAxis(15.0f, 180.0f))));
    const Vec3 ahead = at({0.0f, kY, 15.0f});
    CHECK_FALSE(wantsFire(w, 0, 1, sight({{1, 15.0f}}, 0xFD), normal(), ahead)); // every line clear but seat 1's
    w.karts[0].ammo = sim::kStingerRounds - 1;                                   // started: a press does nothing
    CHECK_FALSE(wantsFire(w, 0, 1, s, normal(), ahead));
}

TEST_CASE("Tri-Rockets: the aim within fireConeCos and 40 m, in clear line, with the cooldown out by the plan tick")
{
    sim::WorldState w = world();
    sim::KartState& me = put(w, 0, 0.0f, 0.0f);
    arm(me, WeaponKind::TriRockets);
    put(w, 1, 0.0f, 30.0f);
    const Sight s = sight({{1, 30.0f}});
    CHECK(wantsFire(w, 0, 1, s, normal(), {0.0f, kY, 30.0f}));
    CHECK(wantsFire(w, 0, 1, s, normal(), offAxis(30.0f, 9.0f))); // normal's cone is 10 degrees
    CHECK_FALSE(wantsFire(w, 0, 1, s, normal(), offAxis(30.0f, 15.0f)));
    CHECK(wantsFire(w, 0, 1, s, easy(), offAxis(30.0f, 15.0f))); // easy's is 20
    CHECK_FALSE(wantsFire(w, 0, 1, s, hard(), offAxis(30.0f, 9.0f)));
    CHECK(wantsFire(w, 0, 1, s, normal(), {0.0f, kY, 39.0f}));
    CHECK_FALSE(wantsFire(w, 0, 1, s, normal(), {0.0f, kY, 41.0f}));
    CHECK_FALSE(wantsFire(w, 0, 1, sight({{1, 30.0f}}, 0), normal(), {0.0f, kY, 30.0f}));
    me.weaponCooldown = kPlanAheadTicks;
    CHECK(wantsFire(w, 0, 1, s, normal(), {0.0f, kY, 30.0f}));
    me.weaponCooldown = kPlanAheadTicks + 1;
    CHECK_FALSE(wantsFire(w, 0, 1, s, normal(), {0.0f, kY, 30.0f}));
}

TEST_CASE("Pocket Mines, the pursuer rule: an enemy within 15 m, more than 120 degrees off, closing at over 1 m/s")
{
    sim::WorldState w = world();
    sim::KartState& me = put(w, 0, 0.0f, 0.0f, 0.0f, 10.0f); // along +z at 10 m/s
    arm(me, WeaponKind::PocketMines);
    const Sight none = sight({});
    // Task 6 retuned which level waits for a pursuer (D12, D16), so the rule is set here, not taken from a level.
    BotSkillDef rule = normal();
    rule.minesNeedPursuer = true;
    const auto wants = [&] { return wantsFire(w, 0, sim::kNoSeat, none, rule, {}); };
    put(w, 1, 0.0f, -8.0f, 0.0f, 15.0f); // behind, gaining 5 m/s
    CHECK(wants());
    put(w, 1, 0.0f, -8.0f, 0.0f, 10.5f); // gaining 0.5 m/s
    CHECK_FALSE(wants());
    put(w, 1, 0.0f, -8.0f, 0.0f, 8.0f); // falling back
    CHECK_FALSE(wants());
    put(w, 1, 0.0f, 12.0f, std::numbers::pi_v<float>, 10.0f); // ahead and closing fast
    CHECK_FALSE(wants());
    put(w, 1, 0.0f, -20.0f, 0.0f, 25.0f); // behind and closing, but 17 m off at the plan tick
    CHECK_FALSE(wants());
    // 8 m off at a bearing, gaining 5 m/s straight at me: the bearing holds to the plan tick, 7 m off. 115 degrees off
    // the forward is not behind; 125 is.
    const auto pursuer = [&](float deg) {
        const Vec3 bearing = planar(offAxis(8.0f, deg));
        put(w, 1, bearing.x, bearing.z).velocity = me.velocity - core::normalized(bearing) * 5.0f;
    };
    pursuer(115.0f);
    CHECK_FALSE(wants());
    pursuer(125.0f);
    CHECK(wants());
    // A shielded or wrecked pursuer is no reason; the cooldown must be out by the plan tick.
    put(w, 1, 0.0f, -8.0f, 0.0f, 15.0f).invulnTicks = kPlanAheadTicks + 1;
    CHECK_FALSE(wants());
    w.karts[1].invulnTicks = kPlanAheadTicks;
    CHECK(wants());
    me.weaponCooldown = kPlanAheadTicks + 1;
    CHECK_FALSE(wants());
    me.weaponCooldown = 0;
    w.karts[1].life = sim::LifeState::Wrecked;
    CHECK_FALSE(wants());
}

TEST_CASE("Pocket Mines, the naive rule: any live enemy within 15 m")
{
    sim::WorldState w = world();
    arm(put(w, 0, 0.0f, 0.0f), WeaponKind::PocketMines);
    // Task 6 retuned which level waits for a pursuer (D12, D16), so the rule is set here, not taken from a level.
    BotSkillDef naive = easy();
    naive.minesNeedPursuer = false;
    const auto wants = [&] { return wantsFire(w, 0, sim::kNoSeat, sight({}), naive, {}); };
    CHECK_FALSE(wants());
    put(w, 2, 0.0f, 14.0f); // ahead and still
    CHECK(wants());
    put(w, 2, 0.0f, 16.0f);
    CHECK_FALSE(wants());
}

TEST_CASE("Pocket Mines skip the spared seats under either rule; an enemy that is not spared still sets them off (M4 "
          "FX1: easy spares humans with mines too)")
{
    sim::WorldState w = world();
    sim::KartState& me = put(w, 0, 0.0f, 0.0f, 0.0f, 10.0f); // along +z at 10 m/s
    arm(me, WeaponKind::PocketMines);
    put(w, 1, 0.0f, -8.0f, 0.0f, 15.0f); // seat 1: 8 m behind, gaining 5 m/s, a pursuer for either rule
    for (const bool pursuer : {true, false}) {
        CAPTURE(pursuer);
        BotSkillDef rule = normal();
        rule.minesNeedPursuer = pursuer;
        const auto wants = [&](uint8_t spared) { return wantsFire(w, 0, sim::kNoSeat, sight({}), rule, {}, spared); };
        CHECK(wants(0));
        CHECK_FALSE(wants(0b0000'0010)); // seat 1 spared
        CHECK(wants(0b0000'0100));       // another seat spared
    }
    // Seat 1 spared, and seat 2, not spared, as near: the mines are for seat 2.
    put(w, 2, 0.0f, -6.0f, 0.0f, 16.0f);
    CHECK(wantsFire(w, 0, sim::kNoSeat, sight({}), normal(), {}, 0b0000'0010));
}

TEST_CASE("Spike Ring: the target within spikeRange and 30 degrees, in clear line; never while it is on")
{
    sim::WorldState w = world();
    sim::KartState& me = put(w, 0, 0.0f, 0.0f);
    arm(me, WeaponKind::SpikeRing);
    const Sight s = sight({{1, 10.0f}});
    put(w, 1, 0.0f, 10.0f);
    CHECK(wantsFire(w, 0, 1, s, normal(), planned(w, 1)));
    CHECK_FALSE(wantsFire(w, 0, 1, sight({{1, 10.0f}}, 0), normal(), planned(w, 1)));
    const Vec3 off = offAxis(10.0f, 35.0f);
    put(w, 1, off.x, off.z);
    CHECK_FALSE(wantsFire(w, 0, 1, s, normal(), planned(w, 1)));
    put(w, 1, 0.0f, 14.0f);
    CHECK_FALSE(wantsFire(w, 0, 1, s, normal(), planned(w, 1))); // normal's 12 m
    BotSkillDef wide = normal(); // Task 6 retuned the levels' ranges (D16), so a 15 m range is set here
    wide.spikeRange = 15.0f;
    CHECK(wantsFire(w, 0, 1, s, wide, planned(w, 1)));
    // The ring is on.
    me.ammo = 0;
    me.weaponCooldown = 300;
    CHECK_FALSE(wantsFire(w, 0, 1, s, wide, planned(w, 1)));
}

TEST_CASE("wantsFire is false at a target shielded past the plan, a wrecked, inactive or missing one, and with an "
          "empty or spent hand")
{
    for (const WeaponKind kind : {WeaponKind::Stinger, WeaponKind::TriRockets, WeaponKind::SpikeRing}) {
        CAPTURE(static_cast<int>(kind));
        sim::WorldState w = world();
        sim::KartState& me = put(w, 0, 0.0f, 0.0f);
        arm(me, kind);
        sim::KartState& target = put(w, 1, 0.0f, 10.0f);
        const Sight s = sight({{1, 10.0f}});
        const Vec3 aim = planned(w, 1);
        REQUIRE(wantsFire(w, 0, 1, s, normal(), aim));
        target.invulnTicks = kPlanAheadTicks + 1;
        CHECK_FALSE(wantsFire(w, 0, 1, s, normal(), aim));
        target.invulnTicks = kPlanAheadTicks; // down by the plan tick
        CHECK(wantsFire(w, 0, 1, s, normal(), aim));
        CHECK_FALSE(wantsFire(w, 0, sim::kNoSeat, s, normal(), aim));
        CHECK_FALSE(wantsFire(w, 0, 0, s, normal(), aim));
        CHECK_FALSE(wantsFire(w, 0, 5, s, normal(), aim)); // inactive
        target.life = sim::LifeState::Wrecked;
        CHECK_FALSE(wantsFire(w, 0, 1, s, normal(), aim));
        target.life = sim::LifeState::Driving;
        me.ammo = 0; // spent
        CHECK_FALSE(wantsFire(w, 0, 1, s, normal(), aim));
        me.weapon = 0;
        CHECK_FALSE(wantsFire(w, 0, 1, s, normal(), aim));
    }
}

// --- fireButtons (D11's debounce) ------------------------------------------------------------------------------------

TEST_CASE("fireButtons presses only after reactionTicks wants in a row, then releases with charge 1 on the next call")
{
    for (const BotLevel level : {BotLevel::Easy, BotLevel::Normal, BotLevel::Hard}) {
        const BotSkillDef& skill = botSkill(level);
        CAPTURE(static_cast<int>(skill.reactionTicks));
        FireMemory m;
        uint8_t charge = 9;
        for (int i = 0; i < skill.reactionTicks; ++i) {
            CHECK(fireButtons(true, skill, m, charge) == 0);
            CHECK(charge == 0);
        }
        CHECK(fireButtons(true, skill, m, charge) == kPress); // at once for hard's 0
        CHECK(charge == 0);
        CHECK(fireButtons(false, skill, m, charge) == sim::kFireReleased); // whatever the want
        CHECK(charge == 1);
        CHECK(fireButtons(false, skill, m, charge) == 0);
        CHECK(charge == 0);
    }
}

TEST_CASE("fireButtons: a dropped want resets the count")
{
    const BotSkillDef& skill = normal();
    REQUIRE(skill.reactionTicks == 6);
    FireMemory m;
    uint8_t charge = 0;
    for (int i = 0; i < 5; ++i) {
        CHECK(fireButtons(true, skill, m, charge) == 0);
    }
    CHECK(fireButtons(false, skill, m, charge) == 0);
    for (int i = 0; i < 6; ++i) {
        CHECK(fireButtons(true, skill, m, charge) == 0);
    }
    CHECK(fireButtons(true, skill, m, charge) == kPress);
}

TEST_CASE("fireButtons never presses in the 12 calls after a press, which no state the brain reads shows yet")
{
    FireMemory m;
    uint8_t charge = 0;
    std::vector<int> presses;
    for (int call = 0; call < 40; ++call) {
        if (fireButtons(true, hard(), m, charge) == kPress) {
            presses.push_back(call);
        }
    }
    CHECK(presses == std::vector<int>{0, 13, 26, 39});
}

TEST_CASE("every fireButtons sequence is canonicalInput-clean: a press, then a release with charge 1")
{
    for (const BotLevel level : {BotLevel::Easy, BotLevel::Normal, BotLevel::Hard}) {
        const BotSkillDef& skill = botSkill(level);
        FireMemory m;
        uint8_t last = 0;
        int presses = 0;
        int sincePress = 1000;
        for (sim::Tick call = 0; call < 5000; ++call) {
            // Wants in runs of random length: a want holds while the hash's low bits stay under its threshold. Task 6:
            // runs long enough for easy's retuned 45-tick reaction to press (D16).
            const bool want = (botHash(11, static_cast<uint8_t>(level), call / 4, 0) & 63) != 0;
            uint8_t charge = 0;
            const sim::InputCmd c{-64, 127, fireButtons(want, skill, m, charge), charge};
            REQUIRE(net::canonicalInput(c) == c);
            REQUIRE((c.buttons == 0 || c.buttons == kPress || c.buttons == sim::kFireReleased));
            REQUIRE((c.buttons == sim::kFireReleased) == (last == kPress)); // a release exactly after each press
            REQUIRE(c.charge == (c.buttons == sim::kFireReleased ? 1 : 0));
            ++sincePress;
            if (c.buttons == kPress) {
                REQUIRE(sincePress > kPlanAheadTicks);
                sincePress = 0;
                ++presses;
            }
            last = c.buttons;
        }
        CHECK(presses > 50);
    }
}

// --- M6 Task 14: the new weapons' fire rules (wantsFire; seat 0 at the origin, facing +z, at rest)
// --------------------

TEST_CASE(
    "Boomer: the target at least 8 m off and within 20 degrees of the forward, in sight or not (a lob; its reach is "
    "boomerCharge's)")
{
    sim::WorldState w = world();
    arm(put(w, 0, 0.0f, 0.0f), WeaponKind::Boomer);
    const auto at = [&](Vec3 p) {
        put(w, 1, p.x, p.z);
        return planned(w, 1);
    };
    const Sight blind = sight({{1, 19.0f}}, 0); // no line clear
    for (const BotSkillDef* skill : {&easy(), &normal(), &hard()}) {
        CHECK(wantsFire(w, 0, 1, blind, *skill, at({0.0f, kY, 19.0f})));
        CHECK(wantsFire(w, 0, 1, blind, *skill, at({0.0f, kY, 8.5f})));
        CHECK(wantsFire(w, 0, 1, blind, *skill, at({0.0f, kY, 29.5f})));
        CHECK_FALSE(wantsFire(w, 0, 1, blind, *skill, at({0.0f, kY, 7.5f})));
        CHECK(wantsFire(w, 0, 1, blind, *skill, at({0.0f, kY, 45.0f})));
        CHECK(wantsFire(w, 0, 1, blind, *skill, at(offAxis(19.0f, 18.0f))));
        CHECK_FALSE(wantsFire(w, 0, 1, blind, *skill, at(offAxis(19.0f, 22.0f))));
    }
}

TEST_CASE(
    "boomerCharge for a still kart (easy's view): the least charge whose shell (the 1.5 m muzzle, then "
    "boomerRange) reaches d; 8 m gives 1, 19 m 26, 30 m 56; 60 while full charge lands within the 4 m splash, and 0 "
    "out of reach")
{
    sim::WorldState w = world();
    const sim::KartState& me = put(w, 0, 0.0f, 0.0f);
    const sim::HandlingDef h;
    const float muzzle = core::length(sim::muzzle(me) - me.position);
    REQUIRE(nearlyEqual(muzzle, 1.5f, 1e-5f));
    const auto charge = [&](float d) {
        put(w, 1, 0.0f, d);
        return boomerCharge(me, planned(w, 1), easy(), h, 0.0f);
    };
    CHECK(charge(8.0f) == 1);
    CHECK(charge(19.0f) == 26);
    CHECK(charge(30.0f) == 56);
    CHECK(charge(35.0f) == 60); // 31.5 m, 3.5 m short
    CHECK(charge(36.0f) == 0);
    CHECK(charge(5.0f) == 0); // charge 1 lands 9.87 m off, 4.87 m past
    CHECK(charge(6.0f) == 1);
    for (float d = 10.0f; d <= 31.0f; d += 0.25f) {
        CAPTURE(d);
        const uint8_t c = charge(d);
        REQUIRE(c >= 1);
        REQUIRE(c <= 60);
        CHECK(muzzle + sim::boomerRange(c) >= d);
        CHECK(muzzle + sim::boomerRange(static_cast<uint8_t>(c - 1)) < d); // the least (boomerRange(0) is the minimum)
    }
}

TEST_CASE(
    "boomerCharge on the move: normal and hard take off the way the kart and the shell go on (the lob "
    "correction), and a near target is out of a fast kart's reach; easy does not, and its draw moves the range by "
    "up to 35%")
{
    sim::WorldState w = world();
    const sim::HandlingDef h;
    // At top speed, so no faster by the launch: 4 m short of the origin now, at it on the plan tick, and 6 m past it at
    // the launch (12 ticks, then the 6-tick wind-up); the shell then flies sqrt(2R/g) with the kart's 20 m/s.
    const sim::KartState& fast = put(w, 0, 0.0f, -4.0f, 0.0f, h.topSpeed);
    const auto landing = [&](uint8_t c) { // from where the kart is now
        const float range = sim::boomerRange(c);
        return 18.0f * sim::kDt * h.topSpeed + 1.5f + range + h.topSpeed * std::sqrt(2.0f * range / h.gravity);
    };
    put(w, 1, 0.0f, 35.0f);
    const Vec3 target = planned(w, 1);
    for (const BotSkillDef* skill : {&normal(), &hard()}) {
        const uint8_t c = boomerCharge(fast, target, *skill, h, 0.0f);
        CAPTURE(static_cast<int>(c));
        REQUIRE(c > 1);
        CHECK(c < 30);
        CHECK(landing(c) >= 39.0f);
        CHECK(landing(static_cast<uint8_t>(c - 1)) < 39.0f);
        put(w, 1, 0.0f, 15.0f); // the least charge lands over 15 m past it
        CHECK(boomerCharge(fast, planned(w, 1), *skill, h, 0.0f) == 0);
        put(w, 1, 0.0f, 35.0f);
    }
    // Easy takes the kart as still, on its planned pose: 35 m is full charge's reach.
    CHECK(boomerCharge(fast, target, easy(), h, 0.0f) == 60);
    put(w, 1, 0.0f, 25.0f);
    // Easy's draw: 25 m x (1 + 0.5 x 0.35) = 29.375 m from rest.
    put(w, 0, 0.0f, 0.0f);
    const uint8_t far = boomerCharge(w.karts[0], planned(w, 1), easy(), h, 0.5f);
    CHECK(1.5f + sim::boomerRange(far) >= 29.375f);
    CHECK(1.5f + sim::boomerRange(static_cast<uint8_t>(far - 1)) < 29.375f);
}

TEST_CASE("Frost Blaster: as Tri-Rockets (fireConeCos, 40 m, clear line); a frozen target is still shot (a second hit "
          "shatters it); rocketAim leads at its 45 m/s")
{
    sim::WorldState w = world();
    sim::KartState& me = put(w, 0, 0.0f, 0.0f);
    arm(me, WeaponKind::FrostBlaster);
    sim::KartState& target = put(w, 1, 0.0f, 30.0f);
    const Sight s = sight({{1, 30.0f}});
    CHECK(wantsFire(w, 0, 1, s, normal(), {0.0f, kY, 30.0f}));
    CHECK(wantsFire(w, 0, 1, s, normal(), offAxis(30.0f, 9.0f)));
    CHECK_FALSE(wantsFire(w, 0, 1, s, normal(), offAxis(30.0f, 15.0f)));
    CHECK(wantsFire(w, 0, 1, s, easy(), offAxis(30.0f, 15.0f)));
    CHECK_FALSE(wantsFire(w, 0, 1, s, normal(), {0.0f, kY, 41.0f}));
    CHECK_FALSE(wantsFire(w, 0, 1, sight({{1, 30.0f}}, 0), normal(), {0.0f, kY, 30.0f}));
    target.freezeTicks = 100;
    CHECK(wantsFire(w, 0, 1, s, normal(), {0.0f, kY, 30.0f}));

    // A target crossing at 10 m/s, 20 m ahead: the Frost Blaster's lead is its own.
    put(w, 1, -2.0f, 20.0f, kPi / 2.0f, 10.0f);
    for (const BotSkillDef* skill : {&normal(), &hard()}) {
        CHECK(rocketMiss(me, w.karts[1], rocketAim(me, w.karts[1], *skill, 0.0f), 45.0f) <= 1.0f);
    }
    sim::KartState rockets = me;
    arm(rockets, WeaponKind::TriRockets);
    CHECK(rocketAim(rockets, w.karts[1], hard(), 0.0f) != rocketAim(me, w.karts[1], hard(), 0.0f));
}

TEST_CASE("Overdrive: as the Spike Ring (spikeRange, 30 degrees, clear line); never while it is on")
{
    sim::WorldState w = world();
    sim::KartState& me = put(w, 0, 0.0f, 0.0f);
    arm(me, WeaponKind::Overdrive);
    const Sight s = sight({{1, 10.0f}});
    put(w, 1, 0.0f, 10.0f);
    CHECK(wantsFire(w, 0, 1, s, normal(), planned(w, 1)));
    CHECK_FALSE(wantsFire(w, 0, 1, sight({{1, 10.0f}}, 0), normal(), planned(w, 1)));
    const Vec3 off = offAxis(10.0f, 35.0f);
    put(w, 1, off.x, off.z);
    CHECK_FALSE(wantsFire(w, 0, 1, s, normal(), planned(w, 1)));
    put(w, 1, 0.0f, 14.0f);
    CHECK_FALSE(wantsFire(w, 0, 1, s, normal(), planned(w, 1))); // normal's 12 m
    CHECK(wantsFire(w, 0, 1, s, easy(), planned(w, 1)));         // easy's 25
    overdriveOn(me);
    CHECK_FALSE(wantsFire(w, 0, 1, s, easy(), planned(w, 1)));
    CHECK_FALSE(unarmed(me)); // it holds the weapon while it is on, as the Spike Ring
}

TEST_CASE("Sentry: deployed when the target is within 20 m in a clear line")
{
    sim::WorldState w = world();
    arm(put(w, 0, 0.0f, 0.0f), WeaponKind::Sentry);
    const Sight s = sight({{1, 15.0f}});
    put(w, 1, 0.0f, 15.0f);
    CHECK(wantsFire(w, 0, 1, s, normal(), planned(w, 1)));
    CHECK_FALSE(wantsFire(w, 0, 1, sight({{1, 15.0f}}, 0), normal(), planned(w, 1)));
    put(w, 1, 0.0f, -19.0f); // behind is as good: the turret looks all round
    CHECK(wantsFire(w, 0, 1, s, normal(), planned(w, 1)));
    put(w, 1, 0.0f, 21.0f);
    CHECK_FALSE(wantsFire(w, 0, 1, s, normal(), planned(w, 1)));
}

TEST_CASE("no weapon fires while its kart is frozen past the plan tick (D13: the sim would ignore the press)")
{
    for (const WeaponKind kind : kAllWeapons) {
        CAPTURE(static_cast<int>(kind));
        sim::WorldState w = world();
        sim::KartState& me = put(w, 0, 0.0f, 0.0f);
        arm(me, kind);
        put(w, 1, 0.0f, 10.0f);
        const Sight s = sight({{1, 10.0f}});
        REQUIRE(wantsFire(w, 0, 1, s, normal(), planned(w, 1)));
        me.freezeTicks = kPlanAheadTicks + 1;
        CHECK_FALSE(wantsFire(w, 0, 1, s, normal(), planned(w, 1)));
        CHECK_FALSE(canFire(me));
        me.freezeTicks = kPlanAheadTicks; // thawed by the plan tick
        CHECK(wantsFire(w, 0, 1, s, normal(), planned(w, 1)));
        CHECK(canFire(me));
    }
}

TEST_CASE("no weapon is spent on an enemy in Overdrive past the plan tick (it is immune), mines included; "
          "chooseTarget passes it over")
{
    for (const WeaponKind kind : kAllWeapons) {
        CAPTURE(static_cast<int>(kind));
        sim::WorldState w = world();
        arm(put(w, 0, 0.0f, 0.0f), kind);
        sim::KartState& target = put(w, 1, 0.0f, 10.0f);
        const Sight s = sight({{1, 10.0f}});
        overdriveOn(target, kPlanAheadTicks + 1);
        CHECK_FALSE(wantsFire(w, 0, 1, s, normal(), planned(w, 1)));
        overdriveOn(target, kPlanAheadTicks); // over by the plan tick
        CHECK(wantsFire(w, 0, 1, s, normal(), planned(w, 1)));
    }
    sim::WorldState w = world();
    put(w, 0, 0.0f, 0.0f);
    overdriveOn(put(w, 1, 0.0f, 10.0f), kPlanAheadTicks + 1);
    put(w, 2, 0.0f, 20.0f);
    const Sight s = sight({{1, 10.0f}, {2, 20.0f}});
    CHECK(chooseTarget(w, 0, 0xFF, s, normal(), sim::kNoSeat) == 2);
    CHECK(chooseTarget(w, 0, 0xFF, s, normal(), 1) == 2);
    CHECK(chooseTarget(w, 0, 0xFF, sight({{1, 10.0f}}), normal(), sim::kNoSeat) == sim::kNoSeat);
    overdriveOn(w.karts[1], kPlanAheadTicks);
    CHECK(chooseTarget(w, 0, 0xFF, s, normal(), sim::kNoSeat) == 1);
}

// --- fireButtons with a hold (the Boomer) ----------------------------------------------------------------------------

TEST_CASE("fireButtons with a hold of n: the press, holds while fewer than n ticks are held, then the release with "
          "them as the charge, exactly as FireEdges would give it; no press in the 12 calls after the release")
{
    for (const uint8_t n : {uint8_t{1}, uint8_t{2}, uint8_t{26}, uint8_t{60}}) {
        CAPTURE(static_cast<int>(n));
        FireMemory m;
        game::FireEdges edges;
        uint8_t charge = 9;
        const auto call = [&](bool want) {
            const sim::InputCmd c{0, 0, fireButtons(want, hard(), m, charge, n), charge};
            REQUIRE(net::canonicalInput(c) == c);
            // The same hold, as a player's button: down on every tick the bot holds it.
            const sim::InputCmd levels{0, 0, static_cast<uint8_t>(c.buttons & sim::kFireHeld), 0};
            REQUIRE(edges.next(levels, false) == c);
            return c;
        };
        REQUIRE(call(true).buttons == kPress);
        for (int i = 1; i < n; ++i) {
            CHECK(call(false).buttons == sim::kFireHeld);
        }
        const sim::InputCmd release = call(false);
        CHECK(release.buttons == sim::kFireReleased);
        CHECK(release.charge == n);
        for (int i = 0; i < kPlanAheadTicks; ++i) {
            CHECK(call(true).buttons == 0);
        }
        CHECK(call(true).buttons == kPress);
    }
}

TEST_CASE("fireButtons: a hold that falls under the ticks already held releases at once, with them as the charge")
{
    FireMemory m;
    uint8_t charge = 0;
    REQUIRE(fireButtons(true, hard(), m, charge, 30) == kPress);
    for (int i = 0; i < 9; ++i) {
        REQUIRE(fireButtons(true, hard(), m, charge, 30) == sim::kFireHeld);
    }
    CHECK(fireButtons(true, hard(), m, charge, 5) == sim::kFireReleased);
    CHECK(charge == 10);
}

// --- the brain's new choices, on Proving Grounds' graph --------------------------------------------------------------

TEST_CASE("a frozen enemy is rammed, armed or not, while its freeze outlasts the drive there (any bump shatters it)")
{
    sim::WorldState w = sim::emptyWorld(1);
    w.tick = 600;
    putOn(w, 0, {-120.0f, 0.0f, -20.0f});
    sim::KartState& target = putOn(w, 1, {-120.0f, 0.0f, 0.0f}, kPi / 2.0f);
    target.freezeTicks = 150;
    std::unique_ptr<BotBrain> unarmedBot = brain(0);
    planFrom(*unarmedBot, w, 0);
    CHECK(unarmedBot->goal() == BotBrain::Goal::Ram);
    CHECK(unarmedBot->target() == 1);

    arm(w.karts[0], WeaponKind::TriRockets);
    std::unique_ptr<BotBrain> armed = brain(0);
    planFrom(*armed, w, 0);
    CHECK(armed->goal() == BotBrain::Goal::Ram);
    CHECK(nearlyEqual(flat(armed->aim()), Vec3{-120.0f, 0.0f, 0.0f}, 0.05f)); // the kart, not a rocket's aim off it

    // Thawed before it could be reached: the box, unarmed; the target, armed.
    target.freezeTicks = 30;
    std::unique_ptr<BotBrain> late = brain(0);
    planFrom(*late, w, 0);
    CHECK(late->goal() == BotBrain::Goal::Target);
    w.karts[0].weapon = 0;
    std::unique_ptr<BotBrain> box = brain(0);
    planFrom(*box, w, 0);
    CHECK(box->goal() == BotBrain::Goal::Box);
}

TEST_CASE("Overdrive, as Spike Ring: a ram while it is on")
{
    sim::WorldState w = sim::emptyWorld(1);
    w.tick = 600;
    overdriveOn(putOn(w, 0, {-120.0f, 0.0f, -20.0f}));
    putOn(w, 1, {-120.0f, 0.0f, 0.0f}, kPi / 2.0f);
    std::unique_ptr<BotBrain> b = brain(0);
    planFrom(*b, w, 0);
    CHECK(b->goal() == BotBrain::Goal::Ram);
    CHECK(b->target() == 1);
}

TEST_CASE("a bot gets clear of an enemy turret within 25 m in a clear line; not of one behind a wall, nor of its own")
{
    sim::WorldState w = sim::emptyWorld(1);
    w.tick = 600;
    const Vec3 me{-120.0f, 0.0f, -30.0f}, at{-120.0f, 0.0f, -18.0f};
    putOn(w, 0, me);
    arm(putOn(w, 1, {-60.0f, 0.0f, 60.0f}), WeaponKind::TriRockets); // armed, so it contends for no box
    turret(w, 1, at);
    std::unique_ptr<BotBrain> b = brain(0);
    planFrom(*b, w, 0);
    CHECK(b->goal() == BotBrain::Goal::Recover);
    INFO("aim (" << b->aim().x << ", " << b->aim().z << ")");
    CHECK(core::length(flat(b->aim()) - at) > 25.0f); // for a point out of its reach

    w.entities[0].ownerSeat = 0; // my own
    std::unique_ptr<BotBrain> own = brain(0);
    planFrom(*own, w, 0);
    CHECK(own->goal() == BotBrain::Goal::Box);

    // Behind the long wall, 25 m off: out of its sight.
    sim::WorldState walled = sim::emptyWorld(1);
    walled.tick = 600;
    putOn(walled, 0, {60.0f, 0.0f, -150.0f}, kPi);
    arm(putOn(walled, 1, {-60.0f, 0.0f, 60.0f}), WeaponKind::TriRockets);
    turret(walled, 1, {60.0f, 0.0f, -175.0f});
    std::unique_ptr<BotBrain> hidden = brain(0);
    planFrom(*hidden, walled, 0);
    CHECK(hidden->goal() == BotBrain::Goal::Box);
}

TEST_CASE("a bot gets clear of an enemy in Overdrive within 20 m, unless in Overdrive itself, and never targets it")
{
    sim::WorldState w = sim::emptyWorld(1);
    w.tick = 600;
    const Vec3 me{-120.0f, 0.0f, -30.0f};
    arm(putOn(w, 0, me), WeaponKind::TriRockets);
    overdriveOn(putOn(w, 1, {-120.0f, 0.0f, -15.0f}, kPi, 5.0f));
    std::unique_ptr<BotBrain> b = brain(0);
    planFrom(*b, w, 0);
    CHECK(b->goal() == BotBrain::Goal::Recover);
    CHECK(b->target() == sim::kNoSeat);
    const Vec3 them = flat(plannedPose(w.karts[1]).position);
    INFO("aim (" << b->aim().x << ", " << b->aim().z << ")");
    CHECK(core::length(flat(b->aim()) - them) > 20.0f);

    overdriveOn(w.karts[0]);
    std::unique_ptr<BotBrain> both = brain(0);
    planFrom(*both, w, 0);
    CHECK(both->goal() != BotBrain::Goal::Recover);
}

// --- in the real simulation, v1's rules ------------------------------------------------------------------------------

TEST_CASE("from rest, a normal or hard bot's Boomer hits an idle kart 20 m ahead within 4 s (the charge to range)")
{
    for (const BotLevel level : {BotLevel::Normal, BotLevel::Hard}) {
        CAPTURE(static_cast<int>(level));
        Scene s;
        s.bot({-120.0f, 0.0f, -20.0f}, 0.0f, level);
        arm(s.rig.state().karts[0], WeaponKind::Boomer);
        s.rig.place(1, {-120.0f, 0.0f, 0.0f}, kPi / 2.0f);
        int shells = 0;
        const int at = s.runUntil(4 * 60, [&](const sim::WorldState& w) {
            for (std::size_t i = 0; i < w.entityCount; ++i) {
                shells += w.entities[i].kind == sim::EntityKind::Shell && w.entities[i].spawnTick + 1 == w.tick ? 1 : 0;
            }
            return w.karts[1].health < sim::kMaxHealth || w.karts[1].life != sim::LifeState::Driving;
        });
        MESSAGE("hit at tick " << at << " after " << shells << " shells");
        CHECK(at >= 0);
        CHECK(shells >= 1); // only a shell can have hurt it
    }
}

TEST_CASE("an unarmed bot rams a frozen kart 15 m ahead to a credited Shatter before it thaws")
{
    Scene s;
    s.bot({-120.0f, 0.0f, -20.0f}, 0.0f, BotLevel::Normal);
    s.rig.place(1, {-120.0f, 0.0f, -5.0f}, kPi / 2.0f);
    s.rig.state().karts[1].freezeTicks = 150;
    const int at =
        s.runUntil(150, [&s](const sim::WorldState&) { return s.wrecks(1, 0, sim::DamageCause::Shatter) > 0; });
    MESSAGE("shattered at tick " << at);
    CHECK(at >= 0);
}

TEST_CASE("an M6 weapon held 10 s is used even with no reason to (the mine lever, generalised): a Sentry, with the "
          "only enemy shielded")
{
    Scene s;
    s.bot({-120.0f, 0.0f, -20.0f}, 0.0f, BotLevel::Normal);
    arm(s.rig.state().karts[0], WeaponKind::Sentry);
    s.rig.place(1, {-120.0f, 0.0f, -5.0f}, kPi / 2.0f);
    s.rig.state().karts[1].invulnTicks = 2000;
    const int at = s.runUntil(12 * 60, [](const sim::WorldState& w) { return w.karts[0].ammo == 0; });
    MESSAGE("deployed at tick " << at);
    CHECK(at >= 10 * 60 - kPlanAheadTicks);
    CHECK(at <= 10 * 60 + 30);
}

TEST_CASE("30 s matches of eight normal bots on Proving Grounds under v1's loot, seeds 1-3: every M6 weapon is picked "
          "up and used")
{
    constexpr int kSeconds = 30;
    const sim::MatchRules rules = sim::v1MatchRules(kSeconds);
    const sim::ArenaDef arena = sim::provingGrounds();
    std::array<int, sim::kWeaponKinds> picked{}, used{};
    for (const uint64_t seed : {uint64_t{1}, uint64_t{2}, uint64_t{3}}) {
        test::BotRig rig(rules, seed);
        for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
            rig.place(seat, arena.spawns.at(seat).ground, arena.spawns.at(seat).yawRad);
            rig.setDriver(seat, test::makeBot(seat, BotLevel::Normal, 0xFF, rules, seed));
        }
        int kills = 0, longestStuck = 0;
        std::array<Vec3, sim::kMaxKarts> anchor{};
        std::array<int, sim::kMaxKarts> stuck{};
        std::array<bool, sim::kMaxKarts> overdrive{};
        rig.run(kSeconds * sim::kTickHz, [&](const sim::WorldState& w, std::span<const sim::SimEvent> events) {
            for (const sim::SimEvent& e : events) {
                if (e.kind == sim::EventKind::LootPicked) {
                    ++picked.at(e.reserved);
                }
                kills += e.kind == sim::EventKind::KartWrecked && e.seatB < sim::kMaxKarts ? 1 : 0;
            }
            for (std::size_t i = 0; i < w.entityCount; ++i) {
                const sim::EntityState& e = w.entities[i];
                const WeaponKind kind = e.kind == sim::EntityKind::Shell       ? WeaponKind::Boomer
                                        : e.kind == sim::EntityKind::FrostShot ? WeaponKind::FrostBlaster
                                        : e.kind == sim::EntityKind::Sentry    ? WeaponKind::Sentry
                                                                               : WeaponKind::None;
                if (e.spawnTick + 1 == w.tick && kind != WeaponKind::None) {
                    ++used[static_cast<std::size_t>(kind)];
                }
            }
            for (std::size_t seat = 0; seat < sim::kMaxKarts; ++seat) {
                const sim::KartState& k = w.karts[seat];
                used[static_cast<std::size_t>(WeaponKind::Overdrive)] +=
                    sim::overdriveActive(k) && !overdrive[seat] ? 1 : 0;
                overdrive[seat] = sim::overdriveActive(k);
                // D15's stuck, as progress: Driving ticks within 5 m of where the run began.
                if (k.life != sim::LifeState::Driving || core::length(flat(k.position - anchor[seat])) > 5.0f) {
                    anchor[seat] = k.position;
                    stuck[seat] = 0;
                }
                longestStuck = std::max(longestStuck, ++stuck[seat]);
            }
        });
        MESSAGE("seed " << seed << ": " << kills << " kills in " << kSeconds << " s, the longest stuck run "
                        << longestStuck << " ticks");
        CHECK(longestStuck <= 5 * sim::kTickHz);
    }
    for (const WeaponKind kind : kNewWeapons) {
        const auto k = static_cast<std::size_t>(kind);
        MESSAGE("weapon " << k << ": picked up " << picked[k] << ", used " << used[k]);
        CHECK(picked[k] >= 1);
        CHECK(used[k] >= 1);
    }
}

} // TEST_SUITE("bots/combat")
