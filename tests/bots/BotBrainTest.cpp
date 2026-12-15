// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The brain (M4 Task 6; D1, D2, D8-D12): ADR-006's think, which composes the navigation, the driving and the combat
// decisions. Hand-built worlds on Proving Grounds' real graph: neutral input where it must be, the goal by what the
// kart holds, the aim on the route, the hostile MXCSR, and the legality of a whole run's inputs (BotRig).
#include "bots/BotBrain.hpp"

#include "bots/BotPose.hpp"
#include "bots/BotRig.hpp"
#include "bots/NavGraph.hpp"
#include "core/DetMath.hpp"
#include "core/Vec3.hpp"
#include "net/model/InputPipeline.hpp"
#include "sim/Events.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/tools/BotHook.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <memory>
#include <numbers>
#include <span>
#include <vector>

using namespace kr;
using namespace kr::bots;
using core::Vec3;
using sim::BotLevel;
using sim::InputCmd;
using sim::Tick;
using sim::WeaponKind;
using Goal = BotBrain::Goal;

namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr std::array<int8_t, 9> kLevels = {-127, -96, -64, -32, 0, 32, 64, 96, 127};

// A live kart on the ground at `ground`, facing yaw (0 is +z), moving along its forward at speed.
sim::KartState& put(sim::WorldState& w, uint8_t seat, Vec3 ground, float yawRad = 0.0f, float speed = 0.0f)
{
    const sim::HandlingDef h;
    sim::placeKart(w.karts.at(seat), h, ground + Vec3{0.0f, sim::rideHeight(h), 0.0f}, yawRad, speed);
    return w.karts.at(seat);
}

void arm(sim::KartState& k, WeaponKind kind)
{
    k.weapon = static_cast<uint8_t>(kind);
    k.ammo = sim::weaponDef(kind).ammo;
    k.weaponCooldown = 0;
}

// The Spike Ring on: pressed (ammo 0) and its cooldown running.
void spikeOn(sim::KartState& k)
{
    k.weapon = static_cast<uint8_t>(WeaponKind::SpikeRing);
    k.ammo = 0;
    k.weaponCooldown = 200;
}

// botMask: bit s for a bot in seat s; every other seat is a player (D10).
std::unique_ptr<BotBrain> brain(uint8_t seat, BotLevel level = BotLevel::Normal,
                                const sim::MatchRules& rules = test::botCombatRules(), uint8_t botMask = 0xFF)
{
    const sim::ArenaDef arena = sim::provingGrounds();
    sim::BotRequest r;
    r.arena = &arena;
    r.rules = rules;
    r.seat = seat;
    r.botMask = botMask;
    r.level = level;
    return std::make_unique<BotBrain>(test::provingGroundsNav(), r);
}

// What the server asks of a brain from one state: the 12 start-up plans, then the plan 12 ticks on. The last answer.
InputCmd planFrom(BotBrain& b, const sim::WorldState& w, uint8_t seat)
{
    InputCmd last{};
    for (int ahead = 0; ahead <= kPlanAheadTicks; ++ahead) {
        last = b.think(w, seat, w.tick + static_cast<Tick>(ahead));
    }
    return last;
}

// The world tick of the brain's first fire press from `w`, asked as the server asks (the 12 start-up plans, then one
// plan a tick) with the karts standing still and the tick moving on; -1 if none within `ticks`.
int firstPress(BotBrain& b, sim::WorldState w, uint8_t seat, int ticks)
{
    const Tick start = w.tick;
    for (int ahead = 0; ahead < kPlanAheadTicks; ++ahead) {
        if ((b.think(w, seat, w.tick + static_cast<Tick>(ahead)).buttons & sim::kFirePressed) != 0) {
            return static_cast<int>(w.tick);
        }
    }
    for (; w.tick < start + static_cast<Tick>(ticks); ++w.tick) {
        if ((b.think(w, seat, w.tick + kPlanAheadTicks).buttons & sim::kFirePressed) != 0) {
            return static_cast<int>(w.tick);
        }
    }
    return -1;
}

constexpr uint8_t kPlayerInSeat0 = 0xFE; // botMask: seat 0 is the player, seats 1-7 bots (practice's)

Vec3 ground(Vec3 p)
{
    return {p.x, 0.0f, p.z};
}

// The seats' karts at their spawns, as a match starts.
void placeAtSpawns(test::BotRig& rig, int seats)
{
    const sim::ArenaDef arena = sim::provingGrounds();
    for (int s = 0; s < seats; ++s) {
        const auto seat = static_cast<uint8_t>(s);
        rig.place(seat, arena.spawns.at(seat).ground, arena.spawns.at(seat).yawRad);
    }
}

} // namespace

TEST_SUITE("bots/brain") {
TEST_CASE("neutral input and no goal for an inactive or a wrecked seat, and once the match is over")
{
    const sim::MatchRules rules = test::botCombatRules(60);
    sim::WorldState w = sim::emptyWorld(1);
    w.tick = 600;
    std::unique_ptr<BotBrain> b = brain(0, BotLevel::Normal, rules);
    CHECK(b->think(w, 0, 612) == InputCmd{}); // inactive
    CHECK(b->goal() == Goal::None);

    put(w, 0, {-120.0f, 0.0f, -30.0f});
    put(w, 1, {-120.0f, 0.0f, 30.0f}, kPi);
    // Not vacuous: the same kart, live, drives.
    CHECK(planFrom(*b, w, 0) != InputCmd{});
    CHECK(b->goal() != Goal::None);

    w.karts[0].life = sim::LifeState::Wrecked;
    CHECK(b->think(w, 0, 613) == InputCmd{});
    CHECK(b->goal() == Goal::None);
    CHECK(b->target() == sim::kNoSeat);
    CHECK(b->box() == -1);

    w.karts[0].life = sim::LifeState::Driving;
    w.tick = rules.matchTicks - kPlanAheadTicks;
    CHECK(b->think(w, 0, rules.matchTicks) == InputCmd{});
    CHECK(b->goal() == Goal::None);
}

TEST_CASE("the goal is a box when unarmed, the target when armed, and a ram with the Spike Ring on (D10)")
{
    sim::WorldState w = sim::emptyWorld(1);
    w.tick = 600;
    put(w, 0, {-120.0f, 0.0f, -30.0f});
    arm(put(w, 1, {-120.0f, 0.0f, 30.0f}, kPi), WeaponKind::TriRockets); // armed, so it contends for no box

    std::unique_ptr<BotBrain> unarmed = brain(0);
    static_cast<void>(planFrom(*unarmed, w, 0));
    CHECK(unarmed->goal() == Goal::Box);
    REQUIRE(unarmed->box() >= 0);
    CHECK(sim::lootReady(w.match, unarmed->box(), w.tick));

    arm(w.karts[0], WeaponKind::TriRockets);
    std::unique_ptr<BotBrain> armed = brain(0);
    static_cast<void>(planFrom(*armed, w, 0));
    CHECK(armed->goal() == Goal::Target);
    CHECK(armed->target() == 1);
    CHECK(armed->box() == -1);

    spikeOn(w.karts[0]);
    std::unique_ptr<BotBrain> ram = brain(0);
    static_cast<void>(planFrom(*ram, w, 0));
    CHECK(ram->goal() == Goal::Ram);
    CHECK(ram->target() == 1);
}

TEST_CASE("on the open floor, with the line to the goal clear, the aim is the goal itself, 50 m away")
{
    sim::WorldState w = sim::emptyWorld(1);
    w.tick = 600;
    const sim::ArenaDef arena = sim::provingGrounds();
    for (std::size_t box = 0; box < arena.lootPoints.size(); ++box) {
        w.match.lootReadyTick[box] = box == 10 ? 0u : 5000u; // only (-120, 0, 50) is ready
    }
    put(w, 0, {-120.0f, 0.0f, 0.0f});
    arm(put(w, 1, {-60.0f, 0.0f, -60.0f}), WeaponKind::TriRockets);
    std::unique_ptr<BotBrain> b = brain(0);
    static_cast<void>(planFrom(*b, w, 0));
    CHECK(b->goal() == Goal::Box);
    CHECK(b->box() == 10);
    CHECK(ground(b->aim()) == arena.lootPoints[10]);
}

TEST_CASE("behind the long wall the aim is a point the kart reaches in a straight line, never the target through it")
{
    sim::WorldState w = sim::emptyWorld(1);
    w.tick = 600;
    arm(put(w, 0, {60.0f, 0.0f, -150.0f}, kPi), WeaponKind::TriRockets);
    put(w, 1, {60.0f, 0.0f, -175.0f});
    std::unique_ptr<BotBrain> b = brain(0);
    static_cast<void>(planFrom(*b, w, 0));
    CHECK(b->goal() == Goal::Target);
    CHECK(b->target() == 1);

    NavQuery q(test::provingGroundsNav());
    const Vec3 me = plannedPose(w.karts[0]).position, target = plannedPose(w.karts[1]).position;
    REQUIRE_FALSE(q.clearLine(me, target));
    const Vec3 aim = b->aim();
    INFO("aim (" << aim.x << ", " << aim.y << ", " << aim.z << ")");
    CHECK(core::length(ground(aim) - ground(target)) > 5.0f);
    CHECK(q.clearLine(me, aim));
    // On the route round an end of the wall, which runs from x = -20 to x = 140: never across it.
    CHECK(aim.z > sim::proving::kWallFaceZ);
}

TEST_CASE("an armed bot does not circle a near target off its nose: it drives on, away, to turn on it from range")
{
    // The target 6 m to the right of a bot with Tri-Rockets: out of its cone, and too near to turn on. Pursuit would
    // circle it (D15's stuck); the bot heads for a point away from it instead.
    sim::WorldState w = sim::emptyWorld(1);
    w.tick = 600;
    arm(put(w, 0, {-120.0f, 0.0f, 0.0f}, 0.0f, 8.0f), WeaponKind::TriRockets);
    put(w, 1, {-114.0f, 0.0f, 0.0f}, kPi, 8.0f);
    std::unique_ptr<BotBrain> b = brain(0);
    static_cast<void>(planFrom(*b, w, 0));
    CHECK(b->goal() == Goal::Target);
    CHECK(b->target() == 1);
    const Vec3 me = plannedPose(w.karts[0]).position, target = plannedPose(w.karts[1]).position;
    const Vec3 toAim = ground(b->aim()) - ground(me), toTarget = ground(target) - ground(me);
    INFO("aim (" << b->aim().x << ", " << b->aim().z << ")");
    CHECK(core::dot(toAim, toTarget) < 0.0f); // away from it

    // From 30 m, on its nose, the bot turns on it again.
    w.karts[1].position = w.karts[0].position + Vec3{0.0f, 0.0f, 30.0f};
    static_cast<void>(b->think(w, 0, w.tick + kPlanAheadTicks + 1));
    const Vec3 again = plannedPose(w.karts[1]).position;
    CHECK(core::dot(ground(b->aim()) - ground(me), ground(again) - ground(me)) > 0.0f);
}

TEST_CASE("a bot that has made no progress for 3 s heads somewhere else (D15's stuck, as progress)")
{
    // An unarmed bot whose box is never picked up: it sits within a metre of where it was, tick after tick, so the
    // brain gives the box up and leaves for a point at least 15 m away.
    sim::WorldState w = sim::emptyWorld(1);
    w.tick = 600;
    put(w, 0, {-120.0f, 0.0f, -30.0f});
    arm(put(w, 1, {-60.0f, 0.0f, 60.0f}), WeaponKind::TriRockets);
    std::unique_ptr<BotBrain> b = brain(0);
    static_cast<void>(planFrom(*b, w, 0));
    REQUIRE(b->goal() == Goal::Box);
    const Vec3 boxAim = b->aim();
    int leftAt = -1; // the drive's own stuck recovery (45 slow ticks) changes the input, not the aim
    for (int i = 1; i <= 4 * 60 && leftAt < 0; ++i) {
        ++w.tick;
        static_cast<void>(b->think(w, 0, w.tick + kPlanAheadTicks));
        leftAt = b->aim() != boxAim ? i : -1;
    }
    MESSAGE("left at tick " << leftAt);
    CHECK(leftAt >= 2 * 60);
    CHECK(leftAt <= 3 * 60 + 1);
    CHECK(b->goal() == Goal::Recover);
    CHECK(b->box() == -1);
}

TEST_CASE("a bot circling one spot for 9 s heads somewhere else (the loiter run, ruling R-M4-1)")
{
    // The kart goes round a circle 3.5 m across the middle at 8 m/s, out of the 4 m progress disc on every lap, so the
    // stuck watchdog never fires; it never leaves a 14 m disc, so the loiter watchdog does.
    sim::WorldState w = sim::emptyWorld(1);
    w.tick = 600;
    const Vec3 centre{-120.0f, 0.0f, -30.0f};
    put(w, 0, centre + Vec3{3.5f, 0.0f, 0.0f});
    arm(put(w, 1, {-60.0f, 0.0f, 60.0f}), WeaponKind::TriRockets);
    std::unique_ptr<BotBrain> b = brain(0);
    static_cast<void>(planFrom(*b, w, 0));
    REQUIRE(b->goal() == Goal::Box);
    int leftAt = -1;
    for (int i = 1; i <= 12 * 60 && leftAt < 0; ++i) {
        ++w.tick;
        const float a = static_cast<float>(i) * (8.0f / 3.5f) / 60.0f; // 8 m/s round 3.5 m
        float s = 0.0f, c = 0.0f;
        core::det::sinCos(a, s, c);
        put(w, 0, centre + Vec3{3.5f * c, 0.0f, 3.5f * s}, a + kPi, 8.0f);
        static_cast<void>(b->think(w, 0, w.tick + kPlanAheadTicks));
        leftAt = b->goal() == Goal::Recover ? i : -1;
    }
    MESSAGE("left at tick " << leftAt);
    CHECK(leftAt >= 8 * 60);
    CHECK(leftAt <= 9 * 60 + 1);
}

TEST_CASE("think under a hostile MXCSR gives the same inputs and the same aim, to the bit, as under a clean one")
{
    struct Run {
        std::vector<InputCmd> inputs;
        std::vector<uint32_t> aimBits;
    };
    const auto run = [] {
        sim::WorldState w = sim::emptyWorld(3);
        w.tick = 600;
        arm(put(w, 0, {-120.0f, 0.0f, -20.0f}, 0.3f, 12.0f), WeaponKind::TriRockets);
        put(w, 1, {-110.0f, 0.0f, 10.0f}, 1.9f, 9.0f).angularVelocity.y = 0.7f;
        put(w, 2, {-140.0f, 0.0f, 25.0f}, -2.0f, 4.0f);
        std::unique_ptr<BotBrain> b = brain(0, BotLevel::Hard);
        Run r;
        for (int i = 0; i < 60; ++i) {
            r.inputs.push_back(b->think(w, 0, w.tick + static_cast<Tick>(kPlanAheadTicks)));
            const Vec3 aim = b->aim();
            for (const float f : {aim.x, aim.y, aim.z}) {
                r.aimBits.push_back(std::bit_cast<uint32_t>(f));
            }
            ++w.tick;
            w.karts[1].position.x += 0.15f;
        }
        return r;
    };
    const Run clean = test::onThreadWithMxcsr(test::kCleanMxcsr, run);
    const Run hostile = test::onThreadWithMxcsr(test::kHostileMxcsr, run);
    CHECK(clean.inputs == hostile.inputs);
    CHECK(clean.aimBits == hostile.aimBits);
}

TEST_CASE("600 ticks of eight bots' inputs are legal: canonical, coarse, and each press released on the next tick")
{
    test::BotRig rig(test::botCombatRules(60), 2);
    placeAtSpawns(rig, sim::kMaxKarts);
    for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        rig.setDriver(seat, test::makeBot(seat, BotLevel::Normal, 0xFF, test::botCombatRules(60), 2));
    }
    std::array<InputCmd, sim::kMaxKarts> previous{};
    int illegal = 0, presses = 0, unreleased = 0, orphanReleases = 0, moving = 0;
    rig.run(600, [&](const sim::WorldState&, std::span<const sim::SimEvent>) {
        for (std::size_t seat = 0; seat < sim::kMaxKarts; ++seat) {
            const InputCmd c = rig.lastInputs()[seat];
            const bool coarse = std::find(kLevels.begin(), kLevels.end(), c.steer) != kLevels.end() &&
                                (c.throttle == -127 || c.throttle == 0 || c.throttle == 127);
            const bool buttonsOk = c.buttons == 0 || c.buttons == (sim::kFireHeld | sim::kFirePressed) ||
                                   (c.buttons == sim::kFireReleased && c.charge == 1);
            illegal += net::canonicalInput(c) == c && coarse && buttonsOk ? 0 : 1;
            const bool pressed = (c.buttons & sim::kFirePressed) != 0;
            const bool wasPressed = (previous[seat].buttons & sim::kFirePressed) != 0;
            const bool released = (c.buttons & sim::kFireReleased) != 0;
            presses += pressed ? 1 : 0;
            unreleased += wasPressed && !released ? 1 : 0;
            orphanReleases += released && !wasPressed ? 1 : 0;
            moving += c.throttle != 0 ? 1 : 0;
            previous[seat] = c;
        }
    });
    MESSAGE("presses ", presses, ", inputs with throttle ", moving, " of ", 600 * sim::kMaxKarts);
    CHECK(illegal == 0);
    CHECK(unreleased == 0);
    CHECK(orphanReleases == 0);
    CHECK(presses > 0); // not vacuous: the bots fought
    CHECK(moving > 600 * sim::kMaxKarts / 2);
}

TEST_CASE("easy targets a bot over the player who is nearer, and normal takes the player (D10; botMask 0xFE)")
{
    sim::WorldState w = sim::emptyWorld(1);
    w.tick = 600;
    arm(put(w, 1, {-120.0f, 0.0f, 0.0f}), WeaponKind::TriRockets);
    put(w, 0, {-120.0f, 0.0f, 20.0f}, kPi); // the player, 20 m ahead
    put(w, 2, {-120.0f, 0.0f, 45.0f}, kPi); // a bot, 45 m ahead
    std::unique_ptr<BotBrain> e = brain(1, BotLevel::Easy, test::botCombatRules(), kPlayerInSeat0);
    static_cast<void>(planFrom(*e, w, 1));
    CHECK(e->target() == 2);
    std::unique_ptr<BotBrain> n = brain(1, BotLevel::Normal, test::botCombatRules(), kPlayerInSeat0);
    static_cast<void>(planFrom(*n, w, 1));
    CHECK(n->target() == 0);
}

TEST_CASE("easy spares the player with Pocket Mines too, the 10 s drop rule included, while a bot enemy is live; "
          "normal does not (D10, D11; M4 FX1)")
{
    // Seat 1 is a bot with mines, along +z at 10 m/s. Seat 2 is a bot 85 m off: an enemy, live or wrecked as set below.
    constexpr int kTicks = 12 * 60; // past the 10 s drop rule, and easy's reaction after it
    const auto scene = [](Vec3 player, float playerSpeed, bool botEnemyLive) {
        sim::WorldState w = sim::emptyWorld(1);
        w.tick = 600;
        arm(put(w, 1, {-120.0f, 0.0f, 0.0f}, 0.0f, 10.0f), WeaponKind::PocketMines);
        put(w, 0, player, 0.0f, playerSpeed);
        put(w, 2, {-60.0f, 0.0f, 60.0f});
        w.karts[2].life = botEnemyLive ? sim::LifeState::Driving : sim::LifeState::Wrecked;
        return w;
    };
    const auto press = [](BotLevel level, const sim::WorldState& w) {
        std::unique_ptr<BotBrain> b = brain(1, level, test::botCombatRules(), kPlayerInSeat0);
        return firstPress(*b, w, 1, kTicks);
    };
    // The player 8 m behind and gaining 5 m/s: a pursuer within 15 m, easy's mine rule.
    const Vec3 behind{-120.0f, 0.0f, -8.0f};
    CHECK(press(BotLevel::Easy, scene(behind, 15.0f, true)) == -1);
    // Not vacuous: with no bot enemy live easy takes the player (D10), and normal never spares one.
    const int easyAlone = press(BotLevel::Easy, scene(behind, 15.0f, false));
    CHECK(easyAlone >= 600);
    CHECK(easyAlone < 600 + 60);
    const int normal = press(BotLevel::Normal, scene(behind, 15.0f, true));
    CHECK(normal >= 600);
    CHECK(normal < 600 + 60);

    // The player standing 10 m ahead: no pursuer, so only the 10 s drop rule (any enemy within 15 m) could press.
    const Vec3 ahead{-120.0f, 0.0f, 10.0f};
    CHECK(press(BotLevel::Easy, scene(ahead, 0.0f, true)) == -1);
    const int lever = press(BotLevel::Easy, scene(ahead, 0.0f, false));
    MESSAGE("easy alone with the player: a pursuer's mine at tick " << easyAlone << ", the drop rule's at " << lever);
    CHECK(lever >= 600 + 600);
    CHECK(lever < 600 + kTicks);
}
} // TEST_SUITE("bots/brain")
