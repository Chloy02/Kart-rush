// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The one-kart scenarios against spike S1's criteria (Task 17, ADR-003): a ramp at each of three angles, three kinds of
// seam, the bridge, a 3 m drop, a wall run on three kinds of wall, and the inside corner. The figures come from the
// product's runners (sim/tools/OneKartScenarios.hpp), which --handling-test reports too; this file holds them to the
// criteria, and to the runners' own checks that the kart was placed and driven (`active`, and progress from its own
// spawn along its heading).
#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/tools/OneKartScenarios.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"
#include "support/MathTestSupport.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

using namespace kr::sim;
using kr::core::Quat;
using kr::core::ScopedSimFpState;
using kr::core::Vec3;
using kr::test::bitsOf;
using kr::test::kHostileMxcsr;
using kr::test::mxcsrSettings;
using kr::test::onThreadWithMxcsr;
using kr::test::provingGroundsWorld;
using namespace kr::sim::proving;

namespace {

// ADR-003's S1 criteria. Penetration is the deepest chassis overlap a run ever had.
constexpr float kMaxPenetration = 0.02f;
constexpr float kMaxRise = 0.3f;
constexpr float kMaxSeamLoss = 0.05f;

// S1's jump distances at 20 m/s, for the ramps of 15, 25 and 35 degrees.
constexpr std::array<float, 3> kS1JumpM = {13.7f, 17.8f, 17.0f};

// Whether `value` is within `fraction` of S1's figure.
[[nodiscard]] bool within(float value, float s1, float fraction)
{
    return std::fabs(value - s1) <= fraction * s1;
}

const HandlingDef& handling()
{
    static const HandlingDef h;
    return h;
}

// The proving grounds' world, built with the default handling, once per thread.
std::shared_ptr<const PhysicsWorld> world()
{
    return provingGroundsWorld();
}

// A run's figures as bit patterns, so that two runs compare bit for bit.
[[nodiscard]] std::vector<uint32_t> figures(const RampRun& r)
{
    return {bitsOf(r.vEntry),
            bitsOf(r.vMinRamp),
            bitsOf(r.vLip),
            bitsOf(r.airTime),
            bitsOf(r.jumpDist),
            bitsOf(r.maxTiltAir),
            bitsOf(r.finalTilt),
            bitsOf(r.maxPen),
            bitsOf(r.vAfterLand),
            bitsOf(r.worstTickDrop),
            bitsOf(r.movedAlong),
            static_cast<uint32_t>(r.reachedLip),
            static_cast<uint32_t>(r.landed),
            static_cast<uint32_t>(r.finite),
            static_cast<uint32_t>(r.active)};
}

[[nodiscard]] std::vector<uint32_t> figures(const DropRun& r)
{
    return {bitsOf(r.bounce),
            bitsOf(r.settle),
            bitsOf(r.maxPen),
            static_cast<uint32_t>(r.touchdown),
            static_cast<uint32_t>(r.chassisHit),
            static_cast<uint32_t>(r.active)};
}

// One figure of a run, moved to just inside its criterion (`inside`) or just outside it.
template <typename Run> struct Edge {
    const char* name;
    void (*set)(Run&, bool inside);
};

// `good` passes, and each edge flips the verdict, by itself, between its inside and its outside value.
template <typename Run, typename Passes>
void checkEdges(const Run& good, const std::type_identity_t<std::vector<Edge<Run>>>& edges, Passes passes)
{
    REQUIRE(passes(good));
    for (const Edge<Run>& edge : edges) {
        const std::string name = edge.name;
        CAPTURE(name);
        Run inside = good;
        edge.set(inside, true);
        CHECK(passes(inside));
        Run outside = good;
        edge.set(outside, false);
        CHECK_FALSE(passes(outside));
    }
}

// A rotation of `degrees` about a unit axis, with libm's sine and cosine: a test's own way to make an orientation.
[[nodiscard]] Quat aboutAxis(Vec3 axis, float degrees)
{
    const float half = 0.5f * degrees * kr::core::kPi / 180.0f;
    const float s = std::sin(half);
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(half)};
}

} // namespace

TEST_SUITE("sim/scenarios-one") {
TEST_CASE("tiltDeg is the angle between the kart's up and the world's up")
{
    const ScopedSimFpState fpState;
    const Vec3 x{1.0f, 0.0f, 0.0f}, y{0.0f, 1.0f, 0.0f}, z{0.0f, 0.0f, 1.0f};
    struct Case {
        Quat orientation;
        float expectDeg;
    };
    // Rolls and pitches of known size, a yaw (which tilts nothing), a mix, and the kart on its roof.
    const std::array<Case, 8> cases = {{
        {Quat{}, 0.0f},
        {aboutAxis(z, 90.0f), 90.0f},
        {aboutAxis(x, 30.0f), 30.0f},
        {aboutAxis(x, -15.0f), 15.0f},
        {aboutAxis(y, 77.0f), 0.0f},
        {aboutAxis(y, 40.0f) * aboutAxis(x, 25.0f), 25.0f},
        {aboutAxis(z, 179.0f), 179.0f},
        {aboutAxis(z, 180.0f), 180.0f},
    }};
    for (const Case& c : cases) {
        KartState k{};
        k.orientation = c.orientation;
        CAPTURE(c.expectDeg);
        // acos is steep near 0 and 180 degrees, where one ulp of the cosine is a few hundredths of a degree.
        CHECK(std::fabs(tiltDeg(k) - c.expectDeg) < 0.05f);
        CHECK(std::fabs(tiltDeg(k) - kr::test::tiltDegLibm(k)) < 0.05f);
    }
}

TEST_CASE("ramps of 15, 25 and 35 degrees at 20 m/s: the kart reaches the lip, lands and goes on")
{
    for (int ramp = 0; ramp < 3; ++ramp) {
        const RampRun r = runRamp(world(), handling(), ramp, 20.0f);
        CAPTURE(ramp);
        MESSAGE("ramp " << kRampDeg[static_cast<std::size_t>(ramp)] << " deg @20: entry " << r.vEntry << " minOnRamp "
                        << r.vMinRamp << " lip " << r.vLip << " worstTickDrop " << 100.0f * r.worstTickDrop << "% air "
                        << r.airTime << " s jump " << r.jumpDist << " m (S1 "
                        << kS1JumpM[static_cast<std::size_t>(ramp)] << ") maxTiltAir " << r.maxTiltAir << " finalTilt "
                        << r.finalTilt << " vAfter " << r.vAfterLand << " pen " << r.maxPen);
        CHECK(r.active);
        CHECK(r.finite);
        CHECK(r.reachedLip);
        CHECK(r.landed);
        // From its own spawn, 30 m before the ramp's foot, to the lip: 36 m along its heading, at least.
        CHECK(r.movedAlong >= kRampLen + 30.0f);
        CHECK(r.finalTilt < 10.0f);
        CHECK(r.maxPen < kMaxPenetration);
        CHECK(r.vAfterLand > 10.0f);
        CHECK(r.worstTickDrop < 0.25f);
        CHECK(passes(r));
        // Reported, and held near S1's so that a ramp that no longer launches is noticed.
        CHECK(r.airTime > 0.0f);
        CHECK(r.jumpDist == doctest::Approx(kS1JumpM[static_cast<std::size_t>(ramp)]).epsilon(0.15));
    }
}

TEST_CASE("the ramp figures respond to the run: a boosted kart arrives faster and jumps farther")
{
    // A measurement and not a constant: the same ramp at a boosted 25 m/s (the runner starts the boost, as S1 does)
    // gives a higher entry speed and a longer jump than at 20 m/s, and a kart with a lower top speed, started at it, a
    // lower entry speed.
    const RampRun base = runRamp(world(), handling(), 1, 20.0f);
    const RampRun boosted = runRamp(world(), handling(), 1, 25.0f);
    CHECK(boosted.vEntry > base.vEntry + 3.0f);
    CHECK(boosted.jumpDist > base.jumpDist + 2.0f);

    HandlingDef slowKart = handling();
    slowKart.topSpeed = 12.0f;
    const RampRun slow = runRamp(world(), slowKart, 1, 12.0f);
    CHECK(slow.vEntry < base.vEntry - 3.0f);
}

TEST_CASE("a ramp that does not exist gives figures that fail every criterion")
{
    for (const int ramp : {-1, 3}) {
        const RampRun r = runRamp(world(), handling(), ramp, 20.0f);
        CAPTURE(ramp);
        CHECK_FALSE(r.active);
        CHECK_FALSE(r.reachedLip);
        CHECK_FALSE(r.landed);
        CHECK_FALSE(passes(r));
    }
}

TEST_CASE("seams at 20 m/s lose under 5% against the control lane, three ways")
{
    const SeamRun control = runSeamLane(world(), handling(), kControlZ);
    MESSAGE("control lane: minV " << control.minV << " coastV@35 " << control.coastV << " landV@50 " << control.landV
                                  << " pen " << control.maxPen);
    REQUIRE(control.active);
    // Full throttle from x = -40 to x = 78, and coasting from x = -2 to 35 (37 m) and from x = 8 to 50 (42 m): every
    // run must have got where its figure is measured, or the loss below compares two defaults.
    REQUIRE(control.movedAlong >= 37.0f);
    REQUIRE(control.coastV > 0.0f);
    REQUIRE(control.landV > 0.0f);
    REQUIRE(control.minV < 1e8f);
    // The setup is pinned to S1's (FINAL_default.log, implementation B: 19.98, 10.75 and 10.20 m/s), because the losses
    // below are ratios: a lane run from a different start, or a lower drop, would shift both runs and still pass.
    CHECK(within(control.minV, 19.98f, 0.03f));
    CHECK(within(control.coastV, 10.75f, 0.03f));
    CHECK(within(control.landV, 10.20f, 0.03f));

    struct Lane {
        const char* name;
        float z;
    };
    const std::array<Lane, 3> lanes = {{{"0.25 m triangles", 0.5f * (kSeamZ0 + kSeamZ1)},
                                        {"sliver triangles", 0.5f * (kSliverZ0 + kSliverZ1)},
                                        {"box tiles", 0.5f * (kTileZ0 + kTileZ1)}}};
    for (const Lane& lane : lanes) {
        const SeamRun s = runSeamLane(world(), handling(), lane.z);
        const SeamLoss loss = seamLoss(control, s);
        const std::string name = lane.name;
        CAPTURE(name);
        MESSAGE("seams " << name << ": loss vs control throttle-min " << 100.0f * loss.throttle << "% coast "
                         << 100.0f * loss.coast << "% landing " << 100.0f * loss.landing << "% worstTickDrop "
                         << 100.0f * s.worstTickDrop << "% pen " << s.maxPen);
        CHECK(s.active);
        CHECK(s.movedAlong >= 37.0f);
        CHECK(s.coastV > 0.0f);
        CHECK(s.landV > 0.0f);
        CHECK(loss.throttle < kMaxSeamLoss);
        CHECK(loss.coast < kMaxSeamLoss);
        CHECK(loss.landing < kMaxSeamLoss);
        CHECK(s.maxPen < kMaxPenetration);
        CHECK(seamPasses(control, s));
    }
}

TEST_CASE("the bridge at 25 m/s: the deck slalom, the road below and a 4 m drop onto the deck")
{
    const BridgeRun b = runBridge(world(), handling());
    MESSAGE("bridge: deck clearance min " << b.minDeckClear << " max " << b.maxDeckRise << " m, maxTilt " << b.maxTilt
                                          << " insideRails " << b.insideRails << ", under-bridge max rise "
                                          << b.maxUnderY << " m, 4 m drop min clearance " << b.dropMinClear
                                          << " m, pen " << b.maxPen);
    CHECK(b.active);
    CHECK(b.finite);
    // The deck run starts at x = 22 and ends at x = 99, the drop's at 24 and 99: 75 m along the heading at the least.
    CHECK(b.movedAlong >= 75.0f);
    CHECK(b.minDeckClear > -0.25f);
    CHECK(b.insideRails);
    // The slalom really leans on a rail (S1's setup: 125 ticks; at a steer of 0.1 instead of 0.8 it never touches one),
    // so that "inside both rails" is a test of the rails. It reaches only the low rail, whatever S1's comment says.
    CHECK(b.railContactTicks > 50);
    CHECK(b.maxDeckRise < kMaxRise);
    CHECK(b.maxTilt < 30.0f);
    CHECK(b.maxUnderY < kMaxRise);
    CHECK(b.dropMinClear > -0.25f);
    CHECK(b.maxPen < kMaxPenetration);
    CHECK(passes(b));
}

TEST_CASE("a 3 m drop settles within 0.5 s and bounces under 0.2 m, and the landing assist is what does it")
{
    const DropRun with = runDrop(world(), handling(), 3.0f);
    MESSAGE("3 m drop: settle " << with.settle << " s bounce " << with.bounce << " m chassisBottomed "
                                << with.chassisHit << " pen " << with.maxPen);
    CHECK(with.active);
    CHECK(with.touchdown > 0);
    CHECK(with.settle <= 0.5f);
    CHECK(with.bounce < 0.2f);
    CHECK(with.maxPen < kMaxPenetration);
    CHECK(passes(with));

    HandlingDef raw = handling();
    raw.landingAssistTicks = 0;
    const DropRun without = runDrop(world(), raw, 3.0f);
    MESSAGE("3 m drop without the landing assist: settle " << without.settle << " s bounce " << without.bounce << " m");
    CHECK(without.active);
    CHECK(without.touchdown > 0);
    // S1: 0.354 m. A drop is four-wheel, the only landing this exercises (wave B's note).
    CHECK(without.bounce >= 0.3f);
    CHECK(with.bounce < without.bounce);
    CHECK(assistMatters(with, without));
}

TEST_CASE("the drop's figures match an independent replay through Simulation::advance")
{
    // The runner is the product's. This replays the same drop with the test's own loop and reads the first wheel
    // contact, the bounce and the settling time off the recorded heights, so that a runner that measured the wrong
    // thing, or stepped without the snapshot ticks' quantisation (step() never quantises), would not agree to the bit.
    constexpr int kTicks = 240;
    const DropRun run = runDrop(world(), handling(), 3.0f);
    Simulation simulation(world(), handling());
    const float rest = rideHeight(handling());
    placeKart(simulation.state().karts[0], handling(), {kOpenX, rest + 3.0f, -40.0f}, 0.0f, 0.0f);
    EventBuffer events;
    const std::array<InputCmd, kMaxKarts> idle{};
    std::vector<float> y, vy;
    int touchdown = -1;
    for (int t = 0; t < kTicks; ++t) {
        events.clear();
        simulation.advance(idle, events);
        const KartState& kart = simulation.state().karts[0];
        y.push_back(kart.position.y);
        vy.push_back(kart.velocity.y);
        if (touchdown < 0 && (kart.flags & (kWheel0 | kWheel1 | kWheel2 | kWheel3)) != 0) {
            touchdown = t;
        }
    }
    // 3 m at 17.2 m/s^2 takes 0.59 s, about 35 ticks.
    REQUIRE(touchdown > 30);
    REQUIRE(touchdown < 45);
    CHECK(run.touchdown == touchdown);

    const float finalY = y.back();
    CHECK(finalY == doctest::Approx(rest).epsilon(0.02));
    CHECK(std::fabs(vy.back()) < 0.1f);
    // The bounce: the highest the chassis stood over its final height from the first tick it moved up.
    std::size_t firstUp = static_cast<std::size_t>(touchdown);
    while (firstUp < y.size() && vy[firstUp] < 0.0f) {
        ++firstUp;
    }
    float bounce = 0.0f;
    for (std::size_t t = firstUp; t < y.size(); ++t) {
        bounce = std::max(bounce, y[t] - finalY);
    }
    CHECK(bitsOf(run.bounce) == bitsOf(bounce));
    // The settling time: back from the end while within 2 cm of the final height and under 0.1 m/s.
    std::size_t settled = y.size();
    while (settled > static_cast<std::size_t>(touchdown) && std::fabs(y[settled - 1] - finalY) < 0.02f &&
           std::fabs(vy[settled - 1]) < 0.1f) {
        --settled;
    }
    CHECK(run.settle == doctest::Approx(static_cast<float>(settled - static_cast<std::size_t>(touchdown)) / 60.0f));
}

TEST_CASE("wall runs at 30 degrees and 25 m/s slide along a box, 2 m segments and a triangle mesh")
{
    struct Wall {
        const char* name;
        float faceZ;
    };
    const std::array<Wall, 3> walls = {
        {{"single box", kWallFaceZ}, {"2 m segments", kSegWallFaceZ}, {"triangle mesh", kMeshWallFaceZ}}};
    WallRun box;
    for (std::size_t i = 0; i < walls.size(); ++i) {
        const WallRun w = runWallRun(world(), handling(), walls[i].faceZ, 25.0f, 30.0f);
        const std::string name = walls[i].name;
        CAPTURE(name);
        MESSAGE("wall " << name << ": pen " << w.maxPen << " tunnelled " << w.tunnelled << " vTangIn " << w.vtIn
                        << " min " << w.minVt << " after0.5s " << w.vtOut << " worstTickDrop "
                        << 100.0f * w.worstTickDrop << "% maxRise " << w.maxRise << " maxTilt " << w.maxTilt);
        CHECK(w.active);
        CHECK(w.touched);
        // S1's entry: 25 m/s at 30 degrees is 21.64 m/s along the wall. A different angle or speed shifts it (15
        // degrees gives 24.1), and every criterion below is a ratio or a bound that would still pass.
        CHECK(within(w.vtIn, 21.64f, 0.02f));
        // 6 m to the wall at 30 degrees is 12 m along the heading, and the kart goes on sliding for seconds after it.
        CHECK(w.movedAlong > 30.0f);
        CHECK(w.minVt > 0.6f * w.vtIn);
        CHECK(w.maxPen < kMaxPenetration);
        CHECK_FALSE(w.tunnelled);
        CHECK(w.maxRise < kMaxRise);
        CHECK(w.maxTilt < 30.0f);
        CHECK(passes(w));
        if (i == 0) {
            box = w;
            REQUIRE(box.minVt > 0.0f);
        } else {
            const float snag = snagLoss(box, w);
            MESSAGE("wall " << name << ": min tangential speed " << w.minVt << " vs " << box.minVt
                            << " on the box: extra loss " << 100.0f * snag << "%");
            CHECK(snag < kMaxSeamLoss);
            CHECK(snagPasses(box, w));
        }
    }
}

TEST_CASE("a wall that takes more of the speed fails the wall criteria")
{
    // The criteria can fail: with ten times the wall penalty the same run no longer slides.
    HandlingDef sticky = handling();
    sticky.wallPenalty = 1.0f;
    const WallRun normal = runWallRun(world(), handling(), kWallFaceZ, 25.0f, 30.0f);
    const WallRun stuck = runWallRun(world(), sticky, kWallFaceZ, 25.0f, 30.0f);
    CHECK(passes(normal));
    CHECK(stuck.touched);
    CHECK(stuck.minVt < normal.minVt);
    CHECK_FALSE(passes(stuck));
}

TEST_CASE("the inside corner: in at 20 m/s, then reverse out")
{
    const CornerRun c = runInsideCorner(world(), handling());
    MESSAGE("inside corner: pen " << c.maxPen << " through " << c.through << " backed out " << c.backedOut
                                  << " m in 2 s, maxRise " << c.maxRise << " corner gap at stop: x " << c.gapX << " z "
                                  << c.gapZ);
    CHECK(c.active);
    // It starts 14 m from the end wall and 6 m off the long one, heading 30 degrees off it: at least 10 m in.
    CHECK(c.movedAlong > 10.0f);
    CHECK(c.maxPen < kMaxPenetration);
    CHECK_FALSE(c.through);
    CHECK(c.backedOut > 3.0f);
    CHECK(c.maxRise < kMaxRise);
    CHECK(passes(c));
    // It really was in the corner, entering as S1's did: S1 stopped 0.93 m from the end wall and 0.73 m from the long
    // one. The entry angle shows in the second (15 degrees instead of 30 gives 0.59), and the criteria above pass
    // either way.
    CHECK(std::fabs(c.gapX - 0.93f) < 0.1f);
    CHECK(std::fabs(c.gapZ - 0.73f) < 0.1f);
}

TEST_CASE("the pass predicates hold S1's thresholds exactly, and the progress floors")
{
    // Each figure on its own, just inside and just outside its criterion, on a run that otherwise passes. "< 0.02 m"
    // is strict, so 0.02 fails; the floors (36, 37, 75, 30 and 10 m) are inclusive. The predicates are what
    // --handling-test reports, so a threshold that drifts there must show here.
    RampRun ramp;
    ramp.vEntry = 20.0f, ramp.vLip = 18.0f, ramp.airTime = 1.0f, ramp.jumpDist = 17.0f, ramp.finalTilt = 0.0f;
    ramp.vAfterLand = 19.0f, ramp.worstTickDrop = 0.03f, ramp.movedAlong = 40.0f;
    ramp.reachedLip = ramp.landed = ramp.finite = ramp.active = true;
    checkEdges(ramp,
               {{"active", [](RampRun& r, bool in) { r.active = in; }},
                {"finite", [](RampRun& r, bool in) { r.finite = in; }},
                {"reachedLip", [](RampRun& r, bool in) { r.reachedLip = in; }},
                {"landed", [](RampRun& r, bool in) { r.landed = in; }},
                {"movedAlong", [](RampRun& r, bool in) { r.movedAlong = in ? 36.0f : 35.9f; }},
                {"finalTilt", [](RampRun& r, bool in) { r.finalTilt = in ? 9.9f : 10.0f; }},
                {"maxPen", [](RampRun& r, bool in) { r.maxPen = in ? 0.0199f : 0.02f; }},
                {"vAfterLand", [](RampRun& r, bool in) { r.vAfterLand = in ? 10.1f : 10.0f; }},
                {"worstTickDrop", [](RampRun& r, bool in) { r.worstTickDrop = in ? 0.249f : 0.25f; }}},
               [](const RampRun& r) { return passes(r); });

    SeamRun control;
    control.minV = 20.0f, control.coastV = 10.0f, control.landV = 10.0f, control.movedAlong = 37.0f;
    control.active = true;
    const std::vector<Edge<SeamRun>> seamEdges{
        {"active", [](SeamRun& r, bool in) { r.active = in; }},
        {"movedAlong", [](SeamRun& r, bool in) { r.movedAlong = in ? 37.0f : 36.9f; }},
        {"minV measured", [](SeamRun& r, bool in) { r.minV = in ? 20.0f : 1e9f; }},
        {"coastV measured", [](SeamRun& r, bool in) { r.coastV = in ? 10.0f : 0.0f; }},
        {"landV measured", [](SeamRun& r, bool in) { r.landV = in ? 10.0f : 0.0f; }}};
    checkEdges(control, seamEdges, [&](const SeamRun& lane) { return seamPasses(control, lane); });
    checkEdges(control, seamEdges, [&](const SeamRun& c) { return seamPasses(c, control); });
    // The lane's own figures: a loss of 4.5% passes and 5.5% fails, each way, and so does the penetration.
    checkEdges(control,
               {{"throttle loss", [](SeamRun& r, bool in) { r.minV = in ? 19.1f : 18.9f; }},
                {"coast loss", [](SeamRun& r, bool in) { r.coastV = in ? 9.6f : 9.4f; }},
                {"landing loss", [](SeamRun& r, bool in) { r.landV = in ? 9.6f : 9.4f; }},
                {"maxPen", [](SeamRun& r, bool in) { r.maxPen = in ? 0.0199f : 0.02f; }}},
               [&](const SeamRun& lane) { return seamPasses(control, lane); });
    // The control's penetration is not a criterion of the lane.
    SeamRun scraped = control;
    scraped.maxPen = 0.5f;
    CHECK(seamPasses(scraped, control));

    BridgeRun bridge;
    bridge.minDeckClear = -0.01f, bridge.maxDeckRise = 0.0f, bridge.maxTilt = 1.0f, bridge.maxUnderY = 0.0f;
    bridge.dropMinClear = -0.14f, bridge.movedAlong = 80.0f;
    bridge.insideRails = bridge.finite = bridge.active = true;
    checkEdges(bridge,
               {{"active", [](BridgeRun& r, bool in) { r.active = in; }},
                {"finite", [](BridgeRun& r, bool in) { r.finite = in; }},
                {"insideRails", [](BridgeRun& r, bool in) { r.insideRails = in; }},
                {"movedAlong", [](BridgeRun& r, bool in) { r.movedAlong = in ? 75.0f : 74.9f; }},
                {"minDeckClear", [](BridgeRun& r, bool in) { r.minDeckClear = in ? -0.249f : -0.25f; }},
                {"dropMinClear", [](BridgeRun& r, bool in) { r.dropMinClear = in ? -0.249f : -0.25f; }},
                {"maxDeckRise", [](BridgeRun& r, bool in) { r.maxDeckRise = in ? 0.299f : 0.3f; }},
                {"maxUnderY", [](BridgeRun& r, bool in) { r.maxUnderY = in ? 0.299f : 0.3f; }},
                {"maxTilt", [](BridgeRun& r, bool in) { r.maxTilt = in ? 29.9f : 30.0f; }},
                {"maxPen", [](BridgeRun& r, bool in) { r.maxPen = in ? 0.0199f : 0.02f; }}},
               [](const BridgeRun& r) { return passes(r); });

    DropRun drop;
    drop.bounce = 0.0f, drop.settle = 0.33f, drop.touchdown = 35, drop.active = true;
    checkEdges(drop,
               {{"active", [](DropRun& r, bool in) { r.active = in; }},
                {"touchdown", [](DropRun& r, bool in) { r.touchdown = in ? 35 : 0; }},
                {"settle", [](DropRun& r, bool in) { r.settle = in ? 0.5f : 0.51f; }},
                {"bounce", [](DropRun& r, bool in) { r.bounce = in ? 0.199f : 0.2f; }},
                {"maxPen", [](DropRun& r, bool in) { r.maxPen = in ? 0.0199f : 0.02f; }}},
               [](const DropRun& r) { return passes(r); });
    DropRun assisted = drop, raw = drop;
    assisted.bounce = 0.1f, raw.bounce = 0.35f;
    const std::vector<Edge<DropRun>> rawEdges{{"active", [](DropRun& r, bool in) { r.active = in; }},
                                              {"touchdown", [](DropRun& r, bool in) { r.touchdown = in ? 35 : 0; }}};
    checkEdges(raw, rawEdges, [&](const DropRun& r) { return assistMatters(assisted, r); });
    checkEdges(assisted, rawEdges, [&](const DropRun& r) { return assistMatters(r, raw); });
    checkEdges(raw, {{"bounce floor", [](DropRun& r, bool in) { r.bounce = in ? 0.3f : 0.29f; }}},
               [&](const DropRun& r) { return assistMatters(assisted, r); });
    checkEdges(assisted,
               {{"bounce above the assisted one", [](DropRun& r, bool in) { r.bounce = in ? 0.34f : 0.35f; }}},
               [&](const DropRun& r) { return assistMatters(r, raw); });

    WallRun wall;
    wall.vtIn = 21.6f, wall.minVt = 19.0f, wall.movedAlong = 40.0f, wall.touched = wall.active = true;
    checkEdges(wall,
               {{"active", [](WallRun& r, bool in) { r.active = in; }},
                {"touched", [](WallRun& r, bool in) { r.touched = in; }},
                {"tunnelled", [](WallRun& r, bool in) { r.tunnelled = !in; }},
                {"movedAlong", [](WallRun& r, bool in) { r.movedAlong = in ? 30.0f : 29.9f; }},
                {"slides", [](WallRun& r, bool in) { r.minVt = in ? 13.0f : 12.9f; }}, // 0.6 x 21.6 = 12.96
                {"maxPen", [](WallRun& r, bool in) { r.maxPen = in ? 0.0199f : 0.02f; }},
                {"maxRise", [](WallRun& r, bool in) { r.maxRise = in ? 0.299f : 0.3f; }},
                {"maxTilt", [](WallRun& r, bool in) { r.maxTilt = in ? 29.9f : 30.0f; }}},
               [](const WallRun& r) { return passes(r); });
    WallRun box = wall, other = wall;
    box.minVt = 20.0f;
    other.minVt = 19.1f;
    // The snag is 4.5% inside and 5.5% outside against the box's 20.
    checkEdges(other,
               {{"active", [](WallRun& r, bool in) { r.active = in; }},
                {"touched", [](WallRun& r, bool in) { r.touched = in; }},
                {"movedAlong", [](WallRun& r, bool in) { r.movedAlong = in ? 30.0f : 29.9f; }},
                {"minVt measured", [](WallRun& r, bool in) { r.minVt = in ? 19.1f : 1e9f; }},
                {"snag", [](WallRun& r, bool in) { r.minVt = in ? 19.1f : 18.9f; }}},
               [&](const WallRun& r) { return snagPasses(box, r); });
    checkEdges(box,
               {{"active", [](WallRun& r, bool in) { r.active = in; }},
                {"touched", [](WallRun& r, bool in) { r.touched = in; }},
                {"movedAlong", [](WallRun& r, bool in) { r.movedAlong = in ? 30.0f : 29.9f; }},
                {"minVt measured", [](WallRun& r, bool in) { r.minVt = in ? 20.0f : 0.0f; }}},
               [&](const WallRun& r) { return snagPasses(r, other); });

    CornerRun corner;
    corner.backedOut = 16.0f, corner.movedAlong = 20.0f, corner.active = true;
    checkEdges(corner,
               {{"active", [](CornerRun& r, bool in) { r.active = in; }},
                {"movedAlong", [](CornerRun& r, bool in) { r.movedAlong = in ? 10.0f : 9.9f; }},
                {"through", [](CornerRun& r, bool in) { r.through = !in; }},
                {"backedOut", [](CornerRun& r, bool in) { r.backedOut = in ? 3.1f : 3.0f; }},
                {"maxPen", [](CornerRun& r, bool in) { r.maxPen = in ? 0.0199f : 0.02f; }},
                {"maxRise", [](CornerRun& r, bool in) { r.maxRise = in ? 0.299f : 0.3f; }}},
               [](const CornerRun& r) { return passes(r); });
}

TEST_CASE("the runners give the same figures under a hostile MXCSR, and leave the caller's alone")
{
    const std::vector<uint32_t> rampHere = figures(runRamp(world(), handling(), 1, 20.0f));
    const std::vector<uint32_t> dropHere = figures(runDrop(world(), handling(), 3.0f));

    // A thread of its own, with round-up and no flush-to-zero, builds its own world there and runs both.
    const auto there = onThreadWithMxcsr(kHostileMxcsr, [] {
        const uint32_t entry = mxcsrSettings();
        std::vector<uint32_t> out = figures(runRamp(world(), handling(), 1, 20.0f));
        const std::vector<uint32_t> drop = figures(runDrop(world(), handling(), 3.0f));
        out.insert(out.end(), drop.begin(), drop.end());
        out.push_back(mxcsrSettings() == entry ? 1u : 0u);
        return out;
    });
    std::vector<uint32_t> here = rampHere;
    here.insert(here.end(), dropHere.begin(), dropHere.end());
    here.push_back(1u);
    CHECK(there == here);

    // And on this thread: the caller's own settings are back after a run.
    const uint32_t before = mxcsrSettings();
    const DropRun run = runDrop(world(), handling(), 1.0f);
    CHECK(run.active);
    CHECK(mxcsrSettings() == before);
}

TEST_CASE("a run is deterministic: the same call twice gives the same bits")
{
    CHECK(figures(runRamp(world(), handling(), 0, 20.0f)) == figures(runRamp(world(), handling(), 0, 20.0f)));
    CHECK(figures(runDrop(world(), handling(), 3.0f)) == figures(runDrop(world(), handling(), 3.0f)));
}
} // TEST_SUITE("sim/scenarios-one")
