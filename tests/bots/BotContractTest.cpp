// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The bots' contracts (M4 Task 1): the difficulty table, the tool seam's level names, the stateless hash, the shared
// 12-tick extrapolation, the factory and its process-wide graph cache, and the test rig's call order, which must be
// MatchServer's. Every case here holds for the stubs and for the real bots alike.
#include "bots/BotBrain.hpp"
#include "bots/BotFactory.hpp"
#include "bots/BotPose.hpp"
#include "bots/BotRandom.hpp"
#include "bots/BotRig.hpp"
#include "bots/BotSkill.hpp"
#include "bots/NavGraph.hpp"
#include "core/DetMath.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "net/server/MatchServer.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/tools/BotHook.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/ProvingGrounds.hpp"
#include "support/MathTestSupport.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <initializer_list>
#include <memory>
#include <numbers>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <vector>

using namespace kr;
using namespace kr::bots;
using core::Vec3;
using sim::BotLevel;
using sim::Tick;
using test::nearlyEqual;

static_assert(kPlanAheadTicks == net::kBotPlanAheadTicks, "the bots plan as far ahead as the server asks (D19)");
static_assert(std::is_same_v<sim::SeatDriver, net::SeatBrain>, "a bot is a server seat brain, unchanged (D14)");
// Constant evaluation rejects undefined behaviour, so this also proves the widened shifts at their extremes.
static_assert(botHash(~uint64_t{0}, 255, 0xFFFFFFFFu, 0xFFFFFFFFu) !=
              botHash(~uint64_t{0}, 254, 0xFFFFFFFFu, 0xFFFFFFFFu));

namespace {

struct SkillRow {
    int reactionTicks;
    float aimError;
    bool leadsTarget;
    float fireConeCos, coneDeg;
    float stingerRange;
    bool minesNeedPursuer;
    float spikeRange;
    bool sparesHumans;
    float cornerGrip;
};

void checkRow(const BotSkillDef& s, const SkillRow& want)
{
    CHECK(s.reactionTicks == want.reactionTicks);
    CHECK(s.aimError == want.aimError);
    CHECK(s.leadsTarget == want.leadsTarget);
    CHECK(s.fireConeCos == want.fireConeCos);
    // The literal is the cosine of the angle the table names (libm is allowed in a test).
    CHECK(std::fabs(static_cast<double>(s.fireConeCos) -
                    std::cos(static_cast<double>(want.coneDeg) * std::numbers::pi / 180.0)) < 1e-7);
    CHECK(s.stingerRange == want.stingerRange);
    CHECK(s.minesNeedPursuer == want.minesNeedPursuer);
    CHECK(s.spikeRange == want.spikeRange);
    CHECK(s.sparesHumans == want.sparesHumans);
    CHECK(s.cornerGrip == want.cornerGrip);
}

sim::KartState placed(Vec3 position, float yawRad, float speed)
{
    sim::KartState k{};
    sim::placeKart(k, sim::HandlingDef{}, position, yawRad, speed);
    return k;
}

sim::BotRequest requestFor(const sim::ArenaDef& arena, uint8_t seat)
{
    sim::BotRequest r;
    r.arena = &arena;
    r.rules = test::botCombatRules();
    r.matchSeed = 7;
    r.seat = seat;
    r.botMask = 0xFE;
    r.level = BotLevel::Normal;
    return r;
}

// One driver call, as the probe saw it.
struct Call {
    uint8_t seat;
    Tick stateTick, planTick;
    friend bool operator==(const Call&, const Call&) = default;
};

// A driver that records its calls and plans steer = planTick % 100 at full throttle, so the input a tick ran on names
// the plan tick it was made for.
sim::SeatDriver probe(std::vector<Call>& calls)
{
    return [&calls](const sim::WorldState& w, uint8_t seat, Tick planTick) {
        calls.push_back({seat, w.tick, planTick});
        return sim::InputCmd{static_cast<int8_t>(planTick % 100), 127, 0, 0};
    };
}

// MatchServer's order for `ticks` ticks from tick 0, for drivers on `seats` (ascending): each seat's plans 0-11 from
// tick 0, then before each tick S every seat's plan S + 12 from S.
std::vector<Call> serverOrder(std::initializer_list<uint8_t> seats, int ticks)
{
    std::vector<Call> want;
    for (uint8_t seat : seats) {
        for (Tick plan = 0; plan < static_cast<Tick>(kPlanAheadTicks); ++plan) {
            want.push_back({seat, 0, plan});
        }
    }
    for (Tick s = 0; s < static_cast<Tick>(ticks); ++s) {
        for (uint8_t seat : seats) {
            want.push_back({seat, s, s + static_cast<Tick>(kPlanAheadTicks)});
        }
    }
    return want;
}

} // namespace

TEST_SUITE("bots/contract") {
TEST_CASE("botSkill gives each level's row of the table exactly (D12)")
{
    // Task 6's retune (D12, D16: the levels differ in the soak; recorded in ADR-006 at the close).
    checkRow(botSkill(BotLevel::Easy), {45, 0.35f, false, 0.93969262f, 20.0f, 15.0f, true, 25.0f, true, 0.50f});
    checkRow(botSkill(BotLevel::Normal), {6, 0.087f, true, 0.98480775f, 10.0f, 22.0f, false, 12.0f, false, 0.70f});
    checkRow(botSkill(BotLevel::Hard), {0, 0.026f, true, 0.99452190f, 6.0f, 28.0f, false, 9.0f, false, 0.85f});
}

TEST_CASE("parseBotLevel and botLevelName round-trip the three levels and reject anything else")
{
    for (BotLevel level : {BotLevel::Easy, BotLevel::Normal, BotLevel::Hard}) {
        CHECK(sim::parseBotLevel(sim::botLevelName(level)) == level);
    }
    CHECK(sim::botLevelName(BotLevel::Easy) == "easy");
    CHECK(sim::botLevelName(BotLevel::Normal) == "normal");
    CHECK(sim::botLevelName(BotLevel::Hard) == "hard");
    CHECK_FALSE(sim::parseBotLevel("medium").has_value());
    CHECK_FALSE(sim::parseBotLevel("").has_value());
    CHECK_FALSE(sim::parseBotLevel("Easy").has_value());
    CHECK(sim::BotRequest{}.level == BotLevel::Normal);
}

TEST_CASE("botHash is SplitMix64's finaliser over the widened, xored arguments (D3)")
{
    // SplitMix64's first output from state 0 (the reference implementation's published value).
    CHECK(botHash(0x9E3779B97F4A7C15ull, 0, 0, 0) == 0xE220A8397B1DCDAFull);
    const uint64_t seed = 0x0123456789ABCDEFull;
    CHECK(botHash(seed, 3, 1000, 7) ==
          botHash(seed ^ (uint64_t{3} << 56) ^ (uint64_t{7} << 32) ^ uint64_t{1000}, 0, 0, 0));
}

TEST_CASE("botHash is equal for equal arguments and differs when any one of them changes")
{
    const uint64_t seed = 42;
    const uint8_t seat = 3;
    const Tick tick = 600;
    const uint32_t salt = 9;
    const uint64_t h = botHash(seed, seat, tick, salt);
    CHECK(botHash(seed, seat, tick, salt) == h);
    CHECK(botHash(seed + 1, seat, tick, salt) != h);
    CHECK(botHash(seed, seat + 1, tick, salt) != h);
    CHECK(botHash(seed, seat, tick + 1, salt) != h);
    CHECK(botHash(seed, seat, tick, salt + 1) != h);
}

TEST_CASE("botHash at the arguments' extremes runs clean at run time (UBSan: the shifts are widened first)")
{
    // volatile, so that the call is made at run time, where UBSan watches it.
    volatile uint8_t seat = 255;
    volatile uint32_t salt = 0xFFFFFFFFu;
    volatile Tick tick = 0xFFFFFFFFu;
    const uint64_t h = botHash(~uint64_t{0}, seat, tick, salt);
    CHECK(h == botHash(~uint64_t{0}, 255, 0xFFFFFFFFu, 0xFFFFFFFFu));
}

TEST_CASE("botUnit is the top 24 bits times 2^-23 minus 1: [-1, 1) exactly, and centred over 10,000 hashes")
{
    CHECK(botUnit(0) == -1.0f);
    CHECK(botUnit(~uint64_t{0}) == 1.0f - 0x1p-23f);
    CHECK(botUnit(uint64_t{1} << 63) == 0.0f);
    CHECK(botUnit((uint64_t{1} << 40) - 1) == -1.0f); // the low 40 bits are not used
    double sum = 0.0;
    bool inRange = true;
    for (Tick tick = 0; tick < 10000; ++tick) {
        const float u = botUnit(botHash(1, 2, tick, 3));
        inRange = inRange && u >= -1.0f && u < 1.0f;
        sum += static_cast<double>(u);
    }
    CHECK(inRange);
    CHECK(std::fabs(sum / 10000.0) <= 0.02);
}

TEST_CASE("plannedPose: 10 m/s along +z is 2.0 m further after the 12 ticks, with the pose and speed unchanged")
{
    const sim::KartState k = placed({5.0f, 0.6f, -3.0f}, 0.0f, 10.0f);
    const PlannedPose p = plannedPose(k);
    CHECK(nearlyEqual(p.position, Vec3{5.0f, 0.6f, -1.0f}, 1e-5f));
    CHECK(p.forward == Vec3{0.0f, 0.0f, 1.0f});
    CHECK(p.right == Vec3{1.0f, 0.0f, 0.0f}); // the sim's right: cross(up, forward), where a positive steer turns
    CHECK(nearlyEqual(p.speed, 10.0f, 1e-5f));
    const PlannedPose now = plannedPose(k, 0);
    CHECK(now.position == k.position);
}

TEST_CASE("plannedPose: a yaw rate r turns the forward and the right by r x 0.2 rad (det::sinCos)")
{
    sim::KartState k = placed({0.0f, 0.6f, 0.0f}, 0.0f, 0.0f);
    k.angularVelocity.y = 2.0f;
    float s = 0.0f, c = 0.0f;
    core::det::sinCos(2.0f * (static_cast<float>(kPlanAheadTicks) * sim::kDt), s, c);
    const PlannedPose p = plannedPose(k);
    CHECK(nearlyEqual(p.forward, Vec3{s, 0.0f, c}, 1e-6f));
    CHECK(nearlyEqual(p.right, Vec3{c, 0.0f, -s}, 1e-6f));

    // From another heading, turning the other way: yaw 0.8 at -1.5 rad/s ends at yaw 0.5.
    sim::KartState q = placed({0.0f, 0.6f, 0.0f}, 0.8f, 0.0f);
    q.angularVelocity.y = -1.5f;
    core::det::sinCos(0.5f, s, c);
    const PlannedPose r = plannedPose(q);
    CHECK(nearlyEqual(r.forward, Vec3{s, 0.0f, c}, 1e-5f));
    CHECK(nearlyEqual(r.right, Vec3{c, 0.0f, -s}, 1e-5f));
}

TEST_CASE("plannedPose is planar: a pitched kart's forward is its heading, and a reversing kart's speed is negative")
{
    sim::KartState k = placed({0.0f, 0.6f, 0.0f}, 0.3f, -4.0f);
    float s = 0.0f, c = 0.0f;
    core::det::sinCos(0.175f, s, c); // half of 20 degrees nose up: a rotation about the kart's own x axis
    k.orientation = k.orientation * core::Quat{-s, 0.0f, 0.0f, c};
    const PlannedPose p = plannedPose(k, 6);
    float ys = 0.0f, yc = 0.0f;
    core::det::sinCos(0.3f, ys, yc);
    CHECK(p.forward.y == 0.0f);
    CHECK(p.right.y == 0.0f);
    CHECK(nearlyEqual(p.forward, Vec3{ys, 0.0f, yc}, 1e-6f));
    CHECK(nearlyEqual(p.speed, -4.0f, 1e-5f));
    CHECK(nearlyEqual(p.position, k.position + k.velocity * (6.0f * sim::kDt), 1e-6f));
}

TEST_CASE("botFactory gives every bot seat a driver; a copy of a driver shares its brain, never forks it (D20)")
{
    const sim::ArenaDef arena = sim::provingGrounds();
    const sim::BotFactory factory = botFactory();
    REQUIRE(static_cast<bool>(factory));
    const sim::WorldState w = sim::emptyWorld(7);
    for (uint8_t seat = 1; seat < sim::kMaxKarts; ++seat) {
        const sim::SeatDriver driver = factory(requestFor(arena, seat));
        CHECK(static_cast<bool>(driver));
        CHECK(driver(w, seat, 0) == sim::InputCmd{}); // an inactive seat is neutral
    }
    sim::SeatDriver a = factory(requestFor(arena, 3));
    const sim::SeatDriver b = a;
    const BotDriver* ta = a.target<BotDriver>();
    const BotDriver* tb = b.target<BotDriver>();
    REQUIRE(ta != nullptr);
    REQUIRE(tb != nullptr);
    REQUIRE(ta->brain != nullptr);
    // Both copies hold the one brain, so calling either advances it.
    CHECK(ta->brain == tb->brain);
    CHECK(ta->brain.use_count() == 2);
    // Each bot gets a brain of its own.
    const sim::SeatDriver other = factory(requestFor(arena, 3));
    CHECK(other.target<BotDriver>()->brain != ta->brain);
}

TEST_CASE("botFactory refuses a request with no arena")
{
    sim::BotRequest r;
    CHECK_THROWS_AS(static_cast<void>(botFactory()(r)), std::invalid_argument);
}

TEST_CASE("sharedNavGraph builds once per (arena name, chassis radius) and process, and the rig shares that build")
{
    const sim::ArenaDef arena = sim::provingGrounds();
    const sim::HandlingDef h{};
    const std::shared_ptr<const NavGraph> a = sharedNavGraph(arena, h);
    REQUIRE(a != nullptr);
    CHECK(sharedNavGraph(arena, h) == a);
    CHECK(test::provingGroundsNav() == a);
    sim::HandlingDef wider = h;
    wider.chassisRadius = h.chassisRadius + 0.25f;
    const std::shared_ptr<const NavGraph> b = sharedNavGraph(arena, wider);
    REQUIRE(b != nullptr);
    CHECK(b != a);
    CHECK(sharedNavGraph(arena, wider) == b);
}

TEST_CASE("botCombatRules and makeBot: combat on for the given length, and a bot on Proving Grounds' graph")
{
    const sim::MatchRules rules = test::botCombatRules(60);
    CHECK(rules.combat);
    CHECK(rules.matchTicks == 60u * sim::kTickHz);
    CHECK(test::botCombatRules().matchTicks == 180u * sim::kTickHz);
    const sim::SeatDriver bot = test::makeBot(2, BotLevel::Hard, 0x0C, rules, 5);
    REQUIRE(static_cast<bool>(bot));
    REQUIRE(bot.target<BotDriver>() != nullptr);
    CHECK(bot(sim::emptyWorld(5), 2, 0) == sim::InputCmd{});
}

TEST_CASE("BotRig calls the drivers in MatchServer's order: plans 0-11 from tick 0, then S + 12 before tick S")
{
    std::vector<Call> calls;
    test::BotRig rig;
    rig.place(2, {-120.0f, 0.0f, 0.0f}, 0.0f);
    rig.setDriver(2, probe(calls));
    rig.setDriver(5, probe(calls));
    int ticks = 0;
    bool inputsAsPlanned = true;
    rig.run(30, [&](const sim::WorldState& w, std::span<const sim::SimEvent>) {
        // The state after tick S, which ran on the inputs planned for S.
        const Tick s = w.tick - 1;
        inputsAsPlanned = inputsAsPlanned && s == static_cast<Tick>(ticks) &&
                          rig.lastInputs()[2] == sim::InputCmd{static_cast<int8_t>(s % 100), 127, 0, 0} &&
                          rig.lastInputs()[5] == rig.lastInputs()[2] && rig.lastInputs()[0] == sim::InputCmd{};
        ++ticks;
    });
    CHECK(ticks == 30);
    CHECK(inputsAsPlanned);
    CHECK(rig.state().tick == 30u);
    CHECK(calls == serverOrder({2, 5}, 30));
    // The placed kart ran on the planned full throttle; the other seat has no kart.
    const Vec3 moved = rig.state().karts[2].position - Vec3{-120.0f, 0.0f, 0.0f};
    CHECK(moved.x * moved.x + moved.z * moved.z > 1.0f);
    CHECK(rig.state().karts[5].active == 0);
}

TEST_CASE("BotRig: a run continues the last one, and a driver must be set before the first run")
{
    std::vector<Call> calls;
    test::BotRig rig;
    rig.setDriver(4, probe(calls));
    rig.run(5);
    rig.run(7);
    CHECK(calls == serverOrder({4}, 12));
    CHECK_THROWS_AS(rig.setDriver(1, probe(calls)), std::logic_error);
}
} // TEST_SUITE("bots/contract")
