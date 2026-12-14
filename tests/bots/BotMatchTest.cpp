// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The brain in the real simulation (M4 Task 6): scenarios on Proving Grounds through BotRig (the real graph, the
// 12-tick plan delay, the real weapons), then a whole server-only match of eight bots through the loopback harness, run
// twice for reproducibility (D4), with the behaviour thresholds moved here from Task 7 (review minor 4).
#include "bots/BotFactory.hpp"
#include "bots/BotPose.hpp"
#include "bots/BotRig.hpp"
#include "bots/NavGraph.hpp"
#include "core/FpEnv.hpp"
#include "core/Vec3.hpp"
#include "net/server/MatchServer.hpp"
#include "net/tools/MatchHarness.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/tools/BotHook.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/EntityState.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <memory>
#include <numbers>
#include <span>
#include <vector>

using namespace kr;
using core::Vec3;
using sim::BotLevel;
using sim::EventKind;
using sim::Tick;
using sim::WeaponKind;

namespace {

#ifdef KR_SANITIZE
constexpr bool kSanitized = true;
#else
constexpr bool kSanitized = false;
#endif

constexpr float kPi = std::numbers::pi_v<float>;

[[nodiscard]] float planarDistance(Vec3 a, Vec3 b)
{
    return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.z - b.z) * (a.z - b.z));
}

void arm(sim::KartState& k, WeaponKind kind)
{
    k.weapon = static_cast<uint8_t>(kind);
    k.ammo = sim::weaponDef(kind).ammo;
    k.weaponCooldown = 0;
}

// A one-bot scene: seat 0 is a bot of `level` (the only bot), seat 1 an idle or scripted kart, on combat rules.
struct Scene {
    test::BotRig rig{test::botCombatRules(180)};
    std::vector<sim::SimEvent> events;

    void bot(Vec3 ground, float yaw, BotLevel level, uint8_t botMask = 0x01)
    {
        rig.place(0, ground, yaw);
        rig.setDriver(0, test::makeBot(0, level, botMask, test::botCombatRules(180)));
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
    [[nodiscard]] int count(EventKind kind, uint8_t seatA, uint8_t seatB = sim::kNoSeat) const
    {
        return static_cast<int>(std::count_if(events.begin(), events.end(), [&](const sim::SimEvent& e) {
            return e.kind == kind && e.seatA == seatA && (seatB == sim::kNoSeat || e.seatB == seatB);
        }));
    }
};

// A kart that chases seat `quarry`: full throttle, steering at where it is, coarse.
sim::SeatDriver chaser(uint8_t quarry)
{
    return [quarry](const sim::WorldState& w, uint8_t seat, Tick) {
        const sim::KartState& me = w.karts[seat];
        const bots::PlannedPose p = bots::plannedPose(me);
        const Vec3 to = bots::plannedPose(w.karts[quarry]).position - p.position;
        const float side = core::dot(to, p.right), ahead = core::dot(to, p.forward);
        sim::InputCmd c;
        c.throttle = 127;
        c.steer = side > 0.5f || ahead < 0.0f ? int8_t{127} : side < -0.5f ? int8_t{-127} : int8_t{0};
        return c;
    };
}

// A kart that drives straight on at full throttle.
sim::SeatDriver cruiser()
{
    return [](const sim::WorldState&, uint8_t, Tick) { return sim::InputCmd{0, 127, 0, 0}; };
}

[[nodiscard]] int mines(const sim::WorldState& w)
{
    int n = 0;
    for (std::size_t i = 0; i < w.entityCount; ++i) {
        n += w.entities[i].kind == sim::EntityKind::Mine ? 1 : 0;
    }
    return n;
}

} // namespace

TEST_SUITE("bots/match") {
TEST_CASE("a lone normal bot picks up a box within 6 s")
{
    Scene s;
    const sim::ArenaDef arena = sim::provingGrounds();
    s.bot(arena.spawns[0].ground, arena.spawns[0].yawRad, BotLevel::Normal);
    const int at = s.runUntil(6 * 60, [&s](const sim::WorldState&) { return s.count(EventKind::LootPicked, 0) > 0; });
    MESSAGE("picked up at tick " << at);
    CHECK(at >= 0);
}

TEST_CASE("a hard bot with Tri-Rockets wrecks an idle kart at 90 HP, 25 m ahead, within 12 s (two direct hits)")
{
    Scene s;
    s.bot({-120.0f, 0.0f, -20.0f}, 0.0f, BotLevel::Hard);
    arm(s.rig.state().karts[0], WeaponKind::TriRockets);
    s.rig.place(1, {-120.0f, 0.0f, 5.0f}, kPi);
    s.rig.state().karts[1].health = 90;
    const int at =
        s.runUntil(12 * 60, [&s](const sim::WorldState&) { return s.count(EventKind::KartWrecked, 1, 0) > 0; });
    MESSAGE("wrecked at tick " << at << " after " << s.count(EventKind::EntityHitKart, 1) << " direct hits");
    CHECK(at >= 0);
}

TEST_CASE("a normal bot with Tri-Rockets lands a direct hit on an idle kart 25 m ahead within 8 s")
{
    Scene s;
    s.bot({-120.0f, 0.0f, -20.0f}, 0.0f, BotLevel::Normal);
    arm(s.rig.state().karts[0], WeaponKind::TriRockets);
    s.rig.place(1, {-120.0f, 0.0f, 5.0f}, kPi);
    const int at =
        s.runUntil(8 * 60, [&s](const sim::WorldState&) { return s.count(EventKind::EntityHitKart, 1) > 0; });
    MESSAGE("first direct hit at tick " << at);
    CHECK(at >= 0);
}

TEST_CASE("a hard bot's Tri-Rockets hit a kart crossing at 10 m/s, 20 m ahead, in the real sim (review M4)")
{
    // The sim launches along the forward 6 ticks after the press, so the lead must hold for the heading then.
    Scene s;
    s.bot({-120.0f, 0.0f, -20.0f}, 0.0f, BotLevel::Hard);
    arm(s.rig.state().karts[0], WeaponKind::TriRockets);
    s.rig.place(1, {-140.0f, 0.0f, 0.0f}, kPi / 2.0f, 10.0f); // crossing, eastwards
    s.rig.setDriver(1, cruiser());
    const int at = s.runUntil(6 * 60, [](const sim::WorldState& w) { return w.karts[0].ammo == 0; });
    static_cast<void>(s.runUntil(90, [](const sim::WorldState&) { return false; })); // the last rocket's flight
    MESSAGE("three rockets by tick " << at << ": " << s.count(EventKind::EntityHitKart, 1) << " direct hits");
    CHECK(at >= 0);
    CHECK(s.count(EventKind::EntityHitKart, 1) >= 2);
}

TEST_CASE("holding Pocket Mines past the lever's 10 s with an enemy within 15 m, it drops one (D11, tuned from 5 s)")
{
    // An idle enemy 10 m ahead: never a pursuer behind and closing, so only the lever drops an easy bot's mine (easy
    // waits for a pursuer).
    Scene s;
    s.bot({-120.0f, 0.0f, -20.0f}, 0.0f, BotLevel::Easy);
    arm(s.rig.state().karts[0], WeaponKind::PocketMines);
    s.rig.place(1, {-120.0f, 0.0f, -10.0f}, kPi);
    const int at = s.runUntil(14 * 60, [](const sim::WorldState& w) { return w.karts[0].ammo < 3; });
    MESSAGE("first mine at tick " << at);
    CHECK(at >= 10 * 60 - bots::kPlanAheadTicks);
    CHECK(at <= 12 * 60 + 30); // the lever, easy's 45-tick reaction and the 12-tick plan, as the enemy nears
}

TEST_CASE("with Pocket Mines and a chaser, it drops a mine within 5 s, and the chaser hits a mine within 12 s")
{
    Scene s;
    s.bot({-120.0f, 0.0f, -20.0f}, 0.0f, BotLevel::Normal);
    arm(s.rig.state().karts[0], WeaponKind::PocketMines);
    s.rig.place(1, {-120.0f, 0.0f, -30.0f}, 0.0f, 6.0f);
    s.rig.setDriver(1, chaser(0));
    int dropped = -1;
    const int hit = s.runUntil(12 * 60, [&](const sim::WorldState& w) {
        if (dropped < 0 && w.karts[0].ammo < 3) {
            dropped = static_cast<int>(w.tick);
        }
        return s.count(EventKind::EntityHitKart, 1) > 0;
    });
    MESSAGE("dropped at tick " << dropped << ", the chaser hit at tick " << hit << "; mines out "
                               << mines(s.rig.state()));
    CHECK(dropped >= 0);
    CHECK(dropped <= 5 * 60);
    CHECK(hit >= 0);
}

TEST_CASE("with the Spike Ring it rams an idle kart 12 m ahead to a wreck within 6 s")
{
    Scene s;
    s.bot({-120.0f, 0.0f, -20.0f}, 0.0f, BotLevel::Normal);
    arm(s.rig.state().karts[0], WeaponKind::SpikeRing);
    s.rig.place(1, {-120.0f, 0.0f, -8.0f}, kPi / 2.0f);
    bool rammed = false;
    const int at = s.runUntil(6 * 60, [&](const sim::WorldState& w) {
        rammed = rammed || sim::spikeActive(w.karts[0]);
        return s.count(EventKind::KartWrecked, 1, 0) > 0;
    });
    MESSAGE("wrecked at tick " << at);
    CHECK(rammed);
    CHECK(at >= 0);
}

TEST_CASE("with the Stinger it starts firing within 1 s at an idle kart 15 m ahead")
{
    Scene s;
    s.bot({-120.0f, 0.0f, -20.0f}, 0.0f, BotLevel::Normal);
    arm(s.rig.state().karts[0], WeaponKind::Stinger);
    s.rig.place(1, {-120.0f, 0.0f, -5.0f}, kPi / 2.0f);
    const int at = s.runUntil(60, [](const sim::WorldState& w) { return sim::stingerFiring(w.karts[0]); });
    MESSAGE("firing at tick " << at);
    CHECK(at >= 0);
}

TEST_CASE("round the long wall: from (60, 0, -150) it comes within 30 m of the target in a clear line (or wrecks it "
          "first, from rocket range) within 25 s, never stuck 5 s")
{
    Scene s;
    s.bot({60.0f, 0.0f, -150.0f}, kPi, BotLevel::Normal);
    arm(s.rig.state().karts[0], WeaponKind::TriRockets);
    s.rig.place(1, {60.0f, 0.0f, -175.0f}, 0.0f);
    const core::ScopedSimFpState fp;
    bots::NavQuery q(test::provingGroundsNav());
    Vec3 anchor = s.rig.state().karts[0].position;
    int run = 0, longest = 0;
    const int at = s.runUntil(25 * 60, [&](const sim::WorldState& w) {
        const Vec3 me = w.karts[0].position, target = w.karts[1].position;
        if (planarDistance(me, anchor) > 5.0f) { // D15's stuck, as progress
            anchor = me;
            run = 0;
        }
        longest = std::max(longest, ++run);
        return (planarDistance(me, target) <= 30.0f && q.clearLine(me, target)) ||
               s.count(EventKind::KartWrecked, 1, 0) > 0;
    });
    MESSAGE("in sight within 30 m, or wrecked, at tick " << at << " (wrecked: " << s.count(EventKind::KartWrecked, 1, 0)
                                                         << "); the longest stuck run " << longest << " ticks");
    CHECK(at >= 0);
    CHECK(longest <= 5 * 60);
}

TEST_CASE("eight normal bots, server-only: the same match twice gives the same inputs and hashes, and the bots get on "
          "with it (D4; the behaviour thresholds)")
{
    // 60 s with the match ending 3 s before, as the soak does; under KR_SANITIZE 34 s, still past the 30 s thresholds.
    const double seconds = kSanitized ? 34.0 : 60.0;
    struct Seen {
        std::vector<std::array<Vec3, sim::kMaxKarts>> positions; // the server's state at each tick, from seat 0's calls
        std::vector<std::array<sim::LifeState, sim::kMaxKarts>> lives;
    };
    const auto run = [seconds](Seen& seen, net::MatchRunDetail& detail) {
        const sim::BotFactory real = bots::botFactory();
        net::MatchRunOptions o;
        o.clients = 0;
        o.serverSeats = sim::kMaxKarts;
        o.seconds = seconds;
        o.rules = test::botCombatRules(static_cast<int>(seconds) - 3);
        o.botLevel = BotLevel::Normal;
        // The real factory's bots, with seat 0's driver noting each state it is asked about (one per server tick).
        o.bots = [&real, &seen](const sim::BotRequest& r) {
            sim::SeatDriver bot = real(r);
            return sim::SeatDriver([bot, &seen](const sim::WorldState& w, uint8_t seat, Tick planTick) {
                if (seat == 0 && planTick == w.tick + bots::kPlanAheadTicks && w.tick == seen.positions.size()) {
                    auto& at = seen.positions.emplace_back();
                    auto& life = seen.lives.emplace_back();
                    for (std::size_t k = 0; k < sim::kMaxKarts; ++k) {
                        at[k] = w.karts[k].position;
                        life[k] = w.karts[k].life;
                    }
                }
                return bot(w, seat, planTick);
            });
        };
        return net::runLoopbackMatch(o, &detail);
    };
    Seen first, second;
    net::MatchRunDetail a, b;
    const net::MatchRunReport ra = run(first, a);
    const net::MatchRunReport rb = run(second, b);
    INFO(ra.toJson());

    // Reproducible: every tick's applied inputs and hash.
    REQUIRE(a.audit.serverTicks.size() == b.audit.serverTicks.size());
    REQUIRE(a.audit.serverTicks.size() > 0);
    int differ = 0;
    for (std::size_t i = 0; i < a.audit.serverTicks.size(); ++i) {
        const net::ServerTickRecord& x = a.audit.serverTicks[i];
        const net::ServerTickRecord& y = b.audit.serverTicks[i];
        bool same = x.tick == y.tick && x.hashAtTick == y.hashAtTick;
        for (std::size_t seat = 0; seat < sim::kMaxKarts; ++seat) {
            same = same && x.applied[seat].cmd == y.applied[seat].cmd;
        }
        differ += same ? 0 : 1;
    }
    CHECK(differ == 0);
    CHECK(a.audit.serverEvents == b.audit.serverEvents);
    CHECK(ra.toJson() == rb.toJson());

    // The behaviour thresholds, on the first run.
    const sim::ArenaDef arena = sim::provingGrounds();
    REQUIRE(first.positions.size() >= 30u * sim::kTickHz);
    for (std::size_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        float farthest = 0.0f;
        for (std::size_t t = 0; t < 20u * sim::kTickHz; ++t) {
            farthest = std::max(farthest, planarDistance(first.positions[t][seat], arena.spawns[seat].ground));
        }
        INFO("seat " << seat << " got " << farthest << " m from its spawn in 20 s");
        CHECK(farthest >= 20.0f);
    }
    Tick firstPickup = 0, firstWreck = 0, firstRespawn = 0;
    for (const sim::SimEvent& e : a.audit.serverEvents) {
        if (e.kind == EventKind::LootPicked && firstPickup == 0) {
            firstPickup = e.tick;
        }
        if (e.kind == EventKind::KartWrecked && firstWreck == 0) {
            firstWreck = e.tick;
        }
    }
    for (std::size_t t = 1; t < first.lives.size() && firstRespawn == 0; ++t) {
        for (std::size_t seat = 0; seat < sim::kMaxKarts; ++seat) {
            if (first.lives[t - 1][seat] == sim::LifeState::Wrecked &&
                first.lives[t][seat] == sim::LifeState::Driving) {
                firstRespawn = static_cast<Tick>(t);
            }
        }
    }
    MESSAGE("the first pickup on tick " << firstPickup << ", wreck on tick " << firstWreck << ", respawn on tick "
                                        << firstRespawn << "; " << ra.botKills << " kills, stuck at most "
                                        << ra.botMaxStuckSeconds << " s");
    CHECK(firstPickup > 0);
    CHECK(firstPickup <= 20u * sim::kTickHz);
    CHECK(firstWreck > 0);
    CHECK(firstWreck <= 30u * sim::kTickHz);
    CHECK(firstRespawn > 0);
    CHECK(firstRespawn <= 30u * sim::kTickHz);
}
} // TEST_SUITE("bots/match")
