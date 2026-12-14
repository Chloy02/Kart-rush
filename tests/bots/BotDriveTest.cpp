// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Driving (M4 Task 3; D8, D9): pure pursuit on the planned pose, speed control, reversing, U-turns and stuck recovery,
// with coarse, held inputs. No navigation: a polyline follower below stands in for the brain's route, and every
// scenario runs through BotRig, so the 12-tick plan delay is real.
#include "bots/BotDrive.hpp"

#include "bots/BotPose.hpp"
#include "bots/BotRig.hpp"
#include "bots/BotSkill.hpp"
#include "core/DetMath.hpp"
#include "core/Vec3.hpp"
#include "net/model/InputPipeline.hpp"
#include "sim/Events.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/tools/BotHook.hpp"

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
using namespace kr::bots;
using core::Vec3;
using sim::BotLevel;
using sim::Tick;

namespace {

constexpr std::array<int8_t, 9> kLevels = {-127, -96, -64, -32, 0, 32, 64, 96, 127};

// sqrt and det::atan2, not libm's hypot and atan2: these feed the follower's choices, and so the bot's inputs, which
// must be the same bits on every platform the tests run on (review I7).
[[nodiscard]] float planarDistance(Vec3 a, Vec3 b)
{
    return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.z - b.z) * (a.z - b.z));
}

[[nodiscard]] float yawTowards(Vec3 from, Vec3 to)
{
    return core::det::atan2(to.x - from.x, to.z - from.z); // forward is (sin yaw, 0, cos yaw)
}

[[nodiscard]] bool legal(sim::InputCmd c)
{
    return c.buttons == 0 && net::canonicalInput(c) == c &&
           std::find(kLevels.begin(), kLevels.end(), c.steer) != kLevels.end() &&
           (c.throttle == -127 || c.throttle == 0 || c.throttle == 127);
}

// A kart on the ground at `ground`, for the direct calls.
[[nodiscard]] sim::KartState placed(Vec3 ground, float yaw, float speed)
{
    const sim::HandlingDef h;
    sim::KartState k{};
    sim::placeKart(k, h, ground + Vec3{0.0f, sim::rideHeight(h), 0.0f}, yaw, speed);
    return k;
}

// The brain's stand-in: a list of points, passed in order. A point is passed when the planned position comes within
// kReach of it or crosses the line through it square to the leg that leads there. The aim is D8's: the farthest of
// the next 4 points within the lookahead, otherwise the next point; `then` is the point after the aim.
struct Route {
    static constexpr float kReach = 3.0f;
    std::vector<Vec3> points;
    bool loop = false;
    BotLevel level = BotLevel::Normal;
    float edgeDistance = 1e9f;
    bool ram = false;

    std::size_t next = 0;
    std::vector<Tick> passedAt; // the state tick each point was passed on
    DriveMemory memory;
    int illegal = 0;

    [[nodiscard]] std::size_t size() const { return points.size(); }
    [[nodiscard]] bool done() const { return !loop && next >= size(); }
    [[nodiscard]] Vec3 at(std::size_t k) const { return points[loop ? k % size() : std::min(k, size() - 1)]; }
};

[[nodiscard]] sim::SeatDriver follow(const std::shared_ptr<Route>& route)
{
    return [route](const sim::WorldState& w, uint8_t seat, Tick) {
        Route& r = *route;
        const sim::KartState& me = w.karts[seat];
        const PlannedPose p = plannedPose(me);
        while (!r.done()) {
            const Vec3 a = r.at(r.next);
            bool passed = planarDistance(p.position, a) < Route::kReach;
            if (!passed && (r.loop || r.next > 0)) {
                const Vec3 prev = r.at(r.next + r.size() - 1);
                const Vec3 leg = a - prev, past = p.position - a;
                passed = leg.x * past.x + leg.z * past.z > 0.0f;
            }
            if (!passed) {
                break;
            }
            r.passedAt.push_back(w.tick);
            ++r.next;
        }
        const std::size_t first = r.done() ? r.size() - 1 : r.next;
        std::size_t aim = first;
        const float reach = lookahead(std::fabs(p.speed), r.edgeDistance);
        for (std::size_t k = first + 1; k < first + 4 && (r.loop || k < r.size()); ++k) {
            if (planarDistance(p.position, r.at(k)) <= reach) {
                aim = k;
            }
        }
        DriveTarget t;
        t.aim = r.at(aim);
        t.then = r.loop || aim + 1 < r.size() ? r.at(aim + 1) : t.aim;
        t.edgeDistance = r.edgeDistance;
        t.ram = r.ram;
        const sim::InputCmd out = drive(me, w.tick, sim::HandlingDef{}, botSkill(r.level), t, r.memory);
        r.illegal += legal(out) ? 0 : 1;
        return out;
    };
}

// What a run through the rig saw, tick by tick (the state after each tick, and the input that tick ran on).
struct Trace {
    std::vector<Vec3> position;
    std::vector<float> speed;
    std::vector<sim::InputCmd> input;

    // The longest run of ticks at or after `from` with a planar speed below 1 m/s.
    [[nodiscard]] int longestSlowRun(std::size_t from = 0) const
    {
        int run = 0, longest = 0;
        for (std::size_t i = from; i < speed.size(); ++i) {
            run = speed[i] < 1.0f ? run + 1 : 0;
            longest = std::max(longest, run);
        }
        return longest;
    }
    [[nodiscard]] double repeatShare() const
    {
        int same = 0;
        for (std::size_t i = 1; i < input.size(); ++i) {
            same += input[i] == input[i - 1] ? 1 : 0;
        }
        return static_cast<double>(same) / static_cast<double>(input.size() - 1);
    }
    // The first tick at which the kart is within `radius` of `goal`, or -1.
    [[nodiscard]] int reached(Vec3 goal, float radius) const
    {
        for (std::size_t i = 0; i < position.size(); ++i) {
            if (planarDistance(position[i], goal) <= radius) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }
};

// Seat 0 at `start` facing `yaw`, from rest, driven by `route` for up to `ticks` ticks, or until `stop` holds.
template <typename Stop>
Trace runRoute(const std::shared_ptr<Route>& route, Vec3 start, float yaw, int ticks, Stop stop)
{
    test::BotRig rig;
    rig.place(0, start, yaw);
    rig.setDriver(0, follow(route));
    Trace trace;
    for (int i = 0; i < ticks && !stop(); ++i) {
        rig.run(1, [&](const sim::WorldState& w, std::span<const sim::SimEvent>) {
            trace.position.push_back(w.karts[0].position);
            trace.speed.push_back(test::planarSpeed(w.karts[0]));
            trace.input.push_back(rig.lastInputs()[0]);
        });
    }
    return trace;
}

Trace runRoute(const std::shared_ptr<Route>& route, Vec3 start, float yaw, int ticks)
{
    return runRoute(route, start, yaw, ticks, [] { return false; });
}

[[nodiscard]] std::shared_ptr<Route> routeTo(std::vector<Vec3> points)
{
    auto route = std::make_shared<Route>();
    route->points = std::move(points);
    return route;
}

// The 8 outer loot points around the open site, anticlockwise seen from above.
const std::vector<Vec3> kCircuit = {{-80.0f, 0.0f, 0.0f},    {-90.0f, 0.0f, 30.0f}, {-120.0f, 0.0f, 50.0f},
                                    {-150.0f, 0.0f, 30.0f},  {-160.0f, 0.0f, 0.0f}, {-150.0f, 0.0f, -30.0f},
                                    {-120.0f, 0.0f, -50.0f}, {-90.0f, 0.0f, -30.0f}};
constexpr int kLaps = 3;

struct CircuitRun {
    Trace trace;
    std::shared_ptr<Route> route;
    int lapTicks = 0; // the three laps, from the start's pass of point 0 to the third return to it
};

CircuitRun runCircuit(BotLevel level)
{
    CircuitRun run;
    run.route = routeTo(kCircuit);
    run.route->loop = true;
    run.route->level = level;
    const std::size_t passes = kLaps * kCircuit.size() + 1;
    const std::shared_ptr<Route> route = run.route;
    // One point more than the laps: the follower passes a point on the planned pose, 12 ticks before the kart does.
    run.trace = runRoute(route, kCircuit[0], yawTowards(kCircuit[0], kCircuit[1]), 60 * 90,
                         [&] { return route->passedAt.size() > passes; });
    if (route->passedAt.size() >= passes) {
        run.lapTicks = static_cast<int>(route->passedAt[passes - 1] - route->passedAt[0]);
    }
    return run;
}

} // namespace

TEST_SUITE("bots/drive") {
TEST_CASE("coarseSteer gives the 9 levels: each level for itself, and +-1 or beyond is full lock")
{
    for (const int8_t level : kLevels) {
        CHECK(coarseSteer(static_cast<float>(level) / 127.0f, 0) == level);
        CHECK(coarseSteer(static_cast<float>(level) / 127.0f, level) == level);
    }
    CHECK(coarseSteer(1.0f, 0) == 127);
    CHECK(coarseSteer(-1.0f, 0) == -127);
    CHECK(coarseSteer(3.0f, -127) == 127);
    CHECK(coarseSteer(-3.0f, 127) == -127);
    // Fed back on itself over a sweep, the output is never anything but a level.
    int8_t last = 0;
    bool onlyLevels = true;
    for (int i = -150; i <= 150; ++i) {
        last = coarseSteer(static_cast<float>(i) / 125.0f, last);
        onlyLevels = onlyLevels && std::find(kLevels.begin(), kLevels.end(), last) != kLevels.end();
    }
    CHECK(onlyLevels);
}

TEST_CASE("coarseSteer holds the last level near it, so a wanted value wobbling +-0.05 on a boundary does not flip")
{
    // Between 32 and 64 the boundary is 48; a wobble of 0.05 is 6.35 steps of 127.
    const float boundary = 48.0f / 127.0f;
    for (const int8_t start : {int8_t{32}, int8_t{64}}) {
        int8_t last = start;
        int flips = 0;
        for (int i = 0; i < 40; ++i) {
            const int8_t out = coarseSteer(boundary + (i % 2 == 0 ? 0.05f : -0.05f), last);
            flips += out != last ? 1 : 0;
            last = out;
        }
        CHECK(flips <= 1);
    }
    // A whole level away is followed at once.
    CHECK(coarseSteer(64.0f / 127.0f, 32) == 64);
    CHECK(coarseSteer(0.0f, 32) == 0);
    CHECK(coarseSteer(-96.0f / 127.0f, 127) == -96);
}

TEST_CASE("lookahead is clamp(0.6 x speed, 5, 16) m, and at most 6 m within 3 m of an edge (D8)")
{
    CHECK(lookahead(0.0f, 1e9f) == 5.0f);
    CHECK(lookahead(15.0f, 1e9f) == doctest::Approx(9.0f));
    CHECK(lookahead(40.0f, 1e9f) == 16.0f);
    CHECK(lookahead(20.0f, 2.9f) == 6.0f);
    CHECK(lookahead(5.0f, 1.0f) == 5.0f);
    CHECK(lookahead(20.0f, 3.0f) == 12.0f);
}

TEST_CASE("Straight: a goal 60 m ahead is reached, within 3 m, in 6 s")
{
    const Vec3 start{-120.0f, 0.0f, -30.0f}, goal{-120.0f, 0.0f, 30.0f};
    const auto route = routeTo({goal});
    const Trace t = runRoute(route, start, 0.0f, 6 * 60);
    const int at = t.reached(goal, 3.0f);
    MESSAGE("reached at tick " << at);
    CHECK(at >= 0);
    CHECK(route->illegal == 0);
}

TEST_CASE("Behind: a goal 25 m behind is reached, within 3 m, in 7 s (a U-turn)")
{
    const Vec3 start{-120.0f, 0.0f, 10.0f}, goal{-120.0f, 0.0f, -15.0f};
    const auto route = routeTo({goal});
    const Trace t = runRoute(route, start, 0.0f, 7 * 60);
    const int at = t.reached(goal, 3.0f);
    MESSAGE("reached at tick " << at);
    CHECK(at >= 0);
    CHECK(route->illegal == 0);
}

TEST_CASE("Behind and close: a goal 5 m behind is reversed to, within 2 m, in 3 s")
{
    const Vec3 start{-120.0f, 0.0f, 0.0f}, goal{-121.0f, 0.0f, -5.0f};
    const auto route = routeTo({goal});
    const Trace t = runRoute(route, start, 0.0f, 3 * 60);
    const int at = t.reached(goal, 2.0f);
    MESSAGE("reached at tick " << at);
    REQUIRE(at >= 0);
    bool forward = false;
    for (int i = 0; i <= at; ++i) {
        forward = forward || t.input[static_cast<std::size_t>(i)].throttle > 0;
    }
    CHECK_FALSE(forward); // it backed all the way
    CHECK(route->illegal == 0);
}

TEST_CASE("Circuit: three laps of the 8 outer loot points, each passed within 4 m, never slow, inputs held (D8, D9)")
{
    std::array<int, 3> lapTicks{};
    for (const BotLevel level : {BotLevel::Easy, BotLevel::Normal, BotLevel::Hard}) {
        CAPTURE(sim::botLevelName(level));
        const CircuitRun run = runCircuit(level);
        const std::size_t passes = kLaps * kCircuit.size() + 1;
        REQUIRE(run.route->passedAt.size() >= passes);
        // The closest the kart came to each point, near the tick the follower passed it.
        float worst = 0.0f;
        for (std::size_t j = 0; j < passes; ++j) {
            const auto at = static_cast<std::ptrdiff_t>(run.route->passedAt[j]);
            const auto from = static_cast<std::size_t>(std::max<std::ptrdiff_t>(0, at - 60));
            const auto to = std::min(run.trace.position.size(), static_cast<std::size_t>(at + 60));
            float closest = 1e9f;
            for (std::size_t i = from; i < to; ++i) {
                closest = std::min(closest, planarDistance(run.trace.position[i], kCircuit[j % kCircuit.size()]));
            }
            worst = std::max(worst, closest);
        }
        const double repeat = run.trace.repeatShare();
        MESSAGE(sim::botLevelName(level) << ": 3 laps in " << run.lapTicks << " ticks, worst pass " << worst
                                         << " m, inputs repeated " << repeat);
        CHECK(worst <= 4.0f);
        CHECK(run.trace.longestSlowRun(60) == 0);
        CHECK(repeat >= 0.70);
        CHECK(run.route->illegal == 0);
        lapTicks[static_cast<std::size_t>(level)] = run.lapTicks;
    }
    CHECK(lapTicks[static_cast<std::size_t>(BotLevel::Hard)] < lapTicks[static_cast<std::size_t>(BotLevel::Easy)]);
}

TEST_CASE("Stuck: wedged on the long wall, it starts recovering within 1 s, is never slow 2 s, and backs 3 m away")
{
    // (60, 0, -156) facing south, 3 m from the long wall's face, with the aim behind the wall.
    const auto route = routeTo({{60.0f, 0.0f, -175.0f}});
    const Trace t = runRoute(route, {60.0f, 0.0f, -156.0f}, std::numbers::pi_v<float>, 6 * 60);
    std::size_t moving = 0;
    while (moving < t.speed.size() && t.speed[moving] < 1.0f) {
        ++moving;
    }
    std::size_t slowed = moving;
    while (slowed < t.speed.size() && t.speed[slowed] >= 1.0f) {
        ++slowed;
    }
    REQUIRE(slowed < t.speed.size());
    std::size_t recovering = slowed;
    while (recovering < t.input.size() && t.input[recovering].throttle >= 0) {
        ++recovering;
    }
    float backed = 0.0f;
    for (std::size_t i = slowed; i < t.position.size(); ++i) {
        backed = std::max(backed, planarDistance(t.position[i], t.position[slowed]));
    }
    MESSAGE("slowed at tick " << slowed << ", recovering at " << recovering << ", longest slow run "
                              << t.longestSlowRun() << ", backed " << backed << " m");
    CHECK(recovering - slowed <= 60);
    CHECK(t.longestSlowRun() <= 120);
    CHECK(backed >= 3.0f);
    CHECK(route->illegal == 0);
}

// Task 6 (the wave-A review's C1, and D15's stuck soak): the next two cases are its drive fixes.
TEST_CASE("Near aims: every aim of a 3 m grid within 9 m, from 0, 8 and 15 m/s, is reached within 1.7 m in 15 s")
{
    // Review C1: the speed cap knew the grip but not the steering lock, so an aim beside the kart (60-120 degrees off
    // the nose, 4-9 m away) was circled for ever, 34 of these 144. 1.7 m is the loot pickup's planar reach.
    const Vec3 o{-120.0f, 0.0f, 0.0f};
    int failed = 0, slowest = 0, total = 0;
    for (const float speed : {0.0f, 8.0f, 15.0f}) {
        for (float dx = -9.0f; dx <= 9.0f; dx += 3.0f) {
            for (float dz = -9.0f; dz <= 9.0f; dz += 3.0f) {
                if (dx == 0.0f && dz == 0.0f) {
                    continue;
                }
                const Vec3 aim = o + Vec3{dx, 0.0f, dz};
                const auto route = routeTo({aim});
                test::BotRig rig;
                rig.place(0, o, 0.0f, speed);
                rig.setDriver(0, follow(route));
                int reachedAt = -1;
                for (int tick = 0; tick < 15 * 60 && reachedAt < 0; ++tick) {
                    rig.run(1);
                    reachedAt = planarDistance(rig.state().karts[0].position, aim) <= 1.7f ? tick : -1;
                }
                INFO("aim (" << dx << ", " << dz << ") from " << speed << " m/s");
                CHECK(reachedAt >= 0);
                CHECK(route->illegal == 0);
                failed += reachedAt < 0 ? 1 : 0;
                slowest = std::max(slowest, reachedAt);
                ++total;
            }
        }
    }
    MESSAGE(failed << " of " << total << " aims not reached; the slowest reached at tick " << slowest);
    CHECK(total == 144);
}

TEST_CASE("U-turn: an aim that moves inside the U-turn's own circle is reached, not circled for ever")
{
    // At 8 m/s, an aim 20 m behind starts a U-turn at full lock (about 4.7 m round). Half a second in, the brain's
    // goal moves to the middle of that circle, where the aim never comes within the U-turn's 60 degrees.
    const Vec3 start{-120.0f, 0.0f, 0.0f}, inside{-115.3f, 0.0f, 0.5f};
    const auto route = routeTo({{-120.0f, 0.0f, -20.0f}});
    test::BotRig rig;
    rig.place(0, start, 0.0f, 8.0f);
    rig.setDriver(0, follow(route));
    rig.run(30);
    route->points[0] = inside;
    int reachedAt = -1;
    for (int tick = 0; tick < 8 * 60 && reachedAt < 0; ++tick) {
        rig.run(1);
        reachedAt = planarDistance(rig.state().karts[0].position, inside) <= 1.7f ? tick : -1;
    }
    MESSAGE("reached at tick " << reachedAt << " after the move");
    CHECK(reachedAt >= 0);
    CHECK(route->illegal == 0);
}

TEST_CASE("Recovery: stuck reversing into the long wall, it recovers forward, away from the wall")
{
    // (60, 0, -156) facing north, the wall's face 3 m behind, the aim 6 m behind through the wall: reversed to.
    const auto route = routeTo({{60.0f, 0.0f, -162.0f}});
    const Trace t = runRoute(route, {60.0f, 0.0f, -156.0f}, 0.0f, 4 * 60);
    const auto forward =
        std::find_if(t.input.begin() + 60, t.input.end(), [](const sim::InputCmd& c) { return c.throttle > 0; });
    float away = 0.0f;
    for (const Vec3 p : t.position) {
        away = std::max(away, p.z - -156.0f);
    }
    MESSAGE("forward again at tick " << (forward - t.input.begin()) << ", " << away << " m north of the start");
    CHECK(forward != t.input.end());
    CHECK(away >= 3.0f);
    CHECK(route->illegal == 0);
}

TEST_CASE("Edge cap: with an edge 1 m away the speed stays at 10.5 m/s or under")
{
    const auto route = routeTo({{-150.0f, 0.0f, 100.0f}});
    route->edgeDistance = 1.0f;
    const Trace t = runRoute(route, {-150.0f, 0.0f, -60.0f}, 0.0f, 5 * 60);
    const float top = *std::max_element(t.speed.begin(), t.speed.end());
    MESSAGE("top speed " << top);
    CHECK(top <= 10.5f);
    CHECK(top >= 8.0f); // it did drive
    CHECK(route->illegal == 0);
}

TEST_CASE("Ram: full throttle even with the aim 90 degrees off, where a plain pursuit brakes for the turn")
{
    const sim::KartState me = placed({0.0f, 0.0f, 0.0f}, 0.0f, 15.0f);
    const sim::HandlingDef h;
    DriveTarget t;
    t.aim = {10.0f, 0.0f, 3.0f}; // to the right of the planned position, 3 m on
    t.then = t.aim;
    t.ram = true;
    DriveMemory rammer;
    CHECK(drive(me, 0, h, botSkill(BotLevel::Normal), t, rammer).throttle == 127);
    t.ram = false;
    DriveMemory pursuer;
    CHECK(drive(me, 0, h, botSkill(BotLevel::Normal), t, pursuer).throttle < 127);
}

TEST_CASE("Ram: a U-turn keeps its 8 m/s cap (review M3), so a rammer turns as tightly as a pursuer")
{
    // At 15 m/s with the target 12 m behind: uncapped, the ram's U-turn swung out to 27 m and took 248 ticks.
    const Vec3 start{-120.0f, 0.0f, 0.0f}, target{-118.0f, 0.0f, -12.0f};
    const auto route = routeTo({target});
    route->ram = true;
    test::BotRig rig;
    rig.place(0, start, 0.0f, 15.0f);
    rig.setDriver(0, follow(route));
    int reachedAt = -1;
    float strayed = 0.0f;
    for (int tick = 0; tick < 10 * 60 && reachedAt < 0; ++tick) {
        rig.run(1);
        const Vec3 p = rig.state().karts[0].position;
        strayed = std::max(strayed, planarDistance(p, start));
        reachedAt = planarDistance(p, target) < 2.0f ? tick : -1;
    }
    MESSAGE("reached at tick " << reachedAt << ", strayed " << strayed << " m");
    CHECK(reachedAt >= 0);
    CHECK(reachedAt <= 220);
    CHECK(strayed <= 18.0f);
}

TEST_CASE("Start-up: the 12 plans on the tick-0 state do not count toward stuck; stuck counts world ticks")
{
    // A kart that cannot move: its state never changes but for the tick.
    sim::KartState me = placed({0.0f, 0.0f, 0.0f}, 0.0f, 0.0f);
    const sim::HandlingDef h;
    DriveTarget t;
    t.aim = {0.0f, 0.0f, 30.0f};
    t.then = t.aim;
    DriveMemory m;
    for (int i = 0; i <= kPlanAheadTicks; ++i) {
        CHECK(drive(me, 0, h, botSkill(BotLevel::Normal), t, m).throttle == 127);
    }
    CHECK(m.slowTicks <= 1);
    // Then one plan per world tick: 30 slow world ticks make it stuck, whatever the calls on tick 0 were (Task 6 tuned
    // D8's 45 to 30: a kart wedged on another for 0.75 s plus the plan delay broke D15's 5 s).
    int recoverAt = -1;
    for (Tick tick = 1; tick <= 60 && recoverAt < 0; ++tick) {
        if (drive(me, tick, h, botSkill(BotLevel::Normal), t, m).throttle < 0) {
            recoverAt = static_cast<int>(tick);
        }
    }
    MESSAGE("recovery planned at state tick " << recoverAt);
    CHECK(recoverAt >= 29);
    CHECK(recoverAt <= 31);
}

TEST_CASE("Legality: whatever the pose, aim, edge and ram, the buttons are 0 and each output is canonical and coarse")
{
    const sim::HandlingDef h;
    int illegal = 0, outputs = 0;
    for (const float speed : {-8.0f, 0.0f, 6.0f, 20.0f}) {
        for (int deg = 0; deg < 360; deg += 15) {
            for (const bool ram : {false, true}) {
                const sim::KartState me = placed({0.0f, 0.0f, 0.0f}, 0.3f, speed);
                const float a = static_cast<float>(deg) * std::numbers::pi_v<float> / 180.0f;
                DriveTarget t;
                t.aim = {12.0f * std::sin(a), 0.0f, 12.0f * std::cos(a)};
                t.then = t.aim + Vec3{5.0f, 0.0f, 0.0f};
                t.edgeDistance = deg % 30 == 0 ? 1.0f : 1e9f;
                t.ram = ram;
                DriveMemory m;
                for (Tick tick = 0; tick < 120; ++tick) {
                    illegal += legal(drive(me, tick, h, botSkill(BotLevel::Hard), t, m)) ? 0 : 1;
                    ++outputs;
                }
            }
        }
    }
    CHECK(outputs > 0);
    CHECK(illegal == 0);
}
} // TEST_SUITE("bots/drive")
