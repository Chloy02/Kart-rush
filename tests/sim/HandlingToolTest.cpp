// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// kartrush --handling-test (Task 24, ADR-003's measurement tool, spec §9 criterion 4): the numbers it measures against
// what ADR-003 says the handling is, the pass or fail of every criterion of the one-kart and several-kart scenarios,
// the JSON that carries them, and the pinned text of that JSON (tests/fixtures/handling-test.json, generated natively
// once; a changed pin needs a reason, ADR-002). The figures come from the product's runners
// (sim/tools/OneKartScenarios.hpp, MultiKartScenarios.hpp), whose own cases hold them to S1's criteria.
#include "core/FpEnv.hpp"
#include "sim/SimHarness.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/tools/HandlingTest.hpp"
#include "sim/tools/MultiKartScenarios.hpp"
#include "sim/tools/OneKartScenarios.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"
#include "support/MathTestSupport.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <doctest/doctest.h>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#ifndef KR_FIXTURE_DIR
#error "KR_FIXTURE_DIR is set by CMakeLists.txt for kr_tests: the tests/fixtures directory itself"
#endif

using namespace kr::sim;
using kr::test::kHostileMxcsr;
using kr::test::mxcsrSettings;
using kr::test::nearlyEqual;
using kr::test::onThreadWithMxcsr;
using kr::test::provingGroundsWorld;

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

// The tool's own run for the default handling, made once for the cases that read it: its exit code, its JSON with the
// timing line, and the report that JSON was made from. The tool builds the proving grounds for itself, so the cases
// that compare its figures with the runners' (which run in the test thread's world) also compare two separately built
// worlds.
struct ToolRun {
    int exitCode = -1;
    std::string timedText;
    HandlingReport report;
};

const ToolRun& toolRun()
{
    static const ToolRun run = [] {
        ToolRun made;
        const std::vector<std::string_view> noArguments;
        made.exitCode = runHandlingTool(noArguments, HandlingDef{}, made.timedText, &made.report);
        return made;
    }();
    return run;
}

const HandlingReport& report()
{
    return toolRun().report;
}

[[nodiscard]] std::string readFixture(const char* name)
{
    std::ifstream in(std::string(KR_FIXTURE_DIR) + "/" + name, std::ios::binary);
    REQUIRE_MESSAGE(in.is_open(), "cannot open the pinned handling output " << name);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// What the tool prints with its timing line, which a run cannot repeat, cut off: the text up to the end of the
// scenario list. Empty if the line is not where it should be.
[[nodiscard]] std::string withoutTiming(const std::string& timed)
{
    constexpr std::string_view kTimingLine = ",\n  \"us_per_tick\": ";
    const std::size_t at = timed.find(kTimingLine);
    return at == std::string::npos ? std::string{} : timed.substr(0, at) + "\n}\n";
}

// The figure after "us_per_tick": in the tool's output, or -1 if there is none.
[[nodiscard]] float timingFigure(const std::string& timed)
{
    constexpr std::string_view kKey = "\"us_per_tick\": ";
    const std::size_t at = timed.find(kKey);
    return at == std::string::npos ? -1.0f : std::strtof(timed.c_str() + at + kKey.size(), nullptr);
}

// A report with every figure at a value whose text is clear, for the formatter's own cases.
[[nodiscard]] HandlingReport sampleReport()
{
    HandlingReport r;
    r.zeroTo95PctS = 1.7333f;
    r.brakeDistance20M = 6.2f;
    r.reverseTopSpeed = 12.0f;
    r.turnRadius10M = 6.204f;
    r.turnRadius20M = 9.6049f;
    r.slip10 = 0.0304f;
    r.slip20 = 0.6244f;
    r.driftStartSpeed = 18.0f;
    r.rampJumpM = {13.694f, 17.756f, 17.021f};
    r.rampAirS = {0.7667f, 1.1512f, 1.3512f};
    r.ledgePushM = {8.158f, 11.858f};
    r.drop3mSettleS = 0.3333f;
    r.drop3mBounceM = 0.0007f;
    r.pileUpResolveS = 0.0667f;
    r.pileUpPeakSpeed = 20.8f;
    r.scenarios = {{"ramp 15 deg", true}, {"say \"hi\"", false}};
    r.usPerTickMean = 87.126f;
    return r;
}

// The text of sampleReport() without its timing, to the line.
constexpr std::string_view kSampleWithoutTiming = "{\n"
                                                  "  \"zero_to_95pct_s\": 1.73,\n"
                                                  "  \"brake_distance_20_m\": 6.20,\n"
                                                  "  \"reverse_top_speed_ms\": 12.00,\n"
                                                  "  \"turn_radius_10_m\": 6.20,\n"
                                                  "  \"turn_radius_20_m\": 9.60,\n"
                                                  "  \"slip_10\": 0.030,\n"
                                                  "  \"slip_20\": 0.624,\n"
                                                  "  \"drift_start_speed_ms\": 18.00,\n"
                                                  "  \"ramp_jump_m\": [13.69, 17.76, 17.02],\n"
                                                  "  \"ramp_air_s\": [0.77, 1.15, 1.35],\n"
                                                  "  \"ledge_push_m\": [8.16, 11.86],\n"
                                                  "  \"drop_3m_settle_s\": 0.33,\n"
                                                  "  \"drop_3m_bounce_m\": 0.00,\n"
                                                  "  \"pile_up_resolve_s\": 0.07,\n"
                                                  "  \"pile_up_peak_speed_ms\": 20.80,\n"
                                                  "  \"scenarios\": [\n"
                                                  "    {\"name\": \"ramp 15 deg\", \"pass\": true},\n"
                                                  "    {\"name\": \"say \\\"hi\\\"\", \"pass\": false}\n"
                                                  "  ]\n"
                                                  "}\n";

// The scenarios' names, in the report's order: Task 17's 15, then Task 18's 14 (the last four are the seat-order ones).
constexpr std::array<std::string_view, 29> kScenarioNames = {"ramp 15 deg at 20 m/s",
                                                             "ramp 25 deg at 20 m/s",
                                                             "ramp 35 deg at 20 m/s",
                                                             "seam 0.25 m triangles at 20 m/s",
                                                             "seam sliver triangles at 20 m/s",
                                                             "seam box tiles at 20 m/s",
                                                             "bridge at 25 m/s",
                                                             "drop 3 m settles and bounces little",
                                                             "drop 3 m: the landing assist matters",
                                                             "wall run 30 deg at 25 m/s: single box",
                                                             "wall run 30 deg at 25 m/s: 2 m segments",
                                                             "wall run 30 deg at 25 m/s: triangle mesh",
                                                             "wall snag: 2 m segments against the box",
                                                             "wall snag: triangle mesh against the box",
                                                             "inside corner",
                                                             "ledge push at 10 m/s",
                                                             "ledge push at 20 m/s",
                                                             "wall pin at 20 m/s: railing",
                                                             "wall pin at 20 m/s: wall",
                                                             "head-on, 40 m/s closing",
                                                             "head-on, 40 m/s closing, 0.6 m offset",
                                                             "head-on, 50 m/s closing",
                                                             "head-on, 80 m/s closing",
                                                             "pile-up of 8, throttle released",
                                                             "pile-up of 8, throttle held",
                                                             "seat order: ledge push at 20 m/s",
                                                             "seat order: wall pin, railing",
                                                             "seat order: wall pin, wall",
                                                             "seat order: pile-up of 8"};

[[nodiscard]] bool failedInJson(const std::string& json, std::string_view name)
{
    return json.find("{\"name\": \"" + std::string(name) + "\", \"pass\": false}") != std::string::npos;
}

// Every figure of a report as bit patterns, and every scenario's verdict; the timing, which is a wall-clock mean, is
// left out.
[[nodiscard]] std::vector<uint32_t> figuresOf(const HandlingReport& r)
{
    std::vector<uint32_t> bits;
    for (const float figure :
         {r.zeroTo95PctS, r.brakeDistance20M, r.reverseTopSpeed, r.turnRadius10M, r.turnRadius20M, r.slip10, r.slip20,
          r.driftStartSpeed, r.drop3mSettleS, r.drop3mBounceM, r.pileUpResolveS, r.pileUpPeakSpeed}) {
        bits.push_back(kr::test::bitsOf(figure));
    }
    for (const float figure : r.rampJumpM) {
        bits.push_back(kr::test::bitsOf(figure));
    }
    for (const float figure : r.rampAirS) {
        bits.push_back(kr::test::bitsOf(figure));
    }
    for (const float figure : r.ledgePushM) {
        bits.push_back(kr::test::bitsOf(figure));
    }
    for (const auto& scenario : r.scenarios) {
        bits.push_back(scenario.second ? 1u : 0u);
    }
    return bits;
}

// An occupied kart at x, finite in every field the criteria read.
[[nodiscard]] KartState aliveKart(float x)
{
    KartState k{};
    k.active = 1;
    k.life = LifeState::Driving;
    k.position = {x, 1.0f, 2.0f};
    k.velocity = {3.0f, 0.0f, 4.0f};
    k.orientation = {0.0f, 0.0f, 0.0f, 1.0f};
    return k;
}

// Runs that pass, for the edge cases to move one figure at a time.
[[nodiscard]] LedgePushRun goodLedgePush()
{
    LedgePushRun r;
    r.finite = true;
    r.contactTick = 7;
    r.pushedOff = true;
    r.flipped = false;
    r.targetSeat = 0;
    r.pusherSeat = 1;
    r.finalKarts = {aliveKart(1.0f), aliveKart(2.0f)};
    r.pairCooldown = 5;
    return r;
}

[[nodiscard]] WallPinRun goodWallPin()
{
    WallPinRun r;
    r.finite = true;
    r.contactTick = 7;
    r.pinnedPenetration = 0.0f;
    r.pusherPenetration = 0.0f;
    r.maxRise = 0.0f;
    r.maxTiltDeg = 0.0f;
    r.pinnedSeat = 0;
    r.pusherSeat = 1;
    r.finalKarts = {aliveKart(1.0f), aliveKart(2.0f)};
    r.pairCooldown = 5;
    return r;
}

[[nodiscard]] HeadOnRun goodHeadOn()
{
    HeadOnRun r;
    r.finite = true;
    r.tunnelled = false;
    r.contactTick = 40;
    r.bumps = 1;
    r.tunnelFixes = 1;
    r.maxPairPenetration = 0.002f;
    r.finalKarts = {aliveKart(1.0f), aliveKart(2.0f)};
    return r;
}

[[nodiscard]] PileUpRun goodPileUp()
{
    PileUpRun r;
    r.finite = true;
    r.firstContact = 30;
    r.resolveSeconds = 0.0667f;
    r.maxSpeedAfter = 20.8f;
    r.finalPairPenetration = 0.002f;
    for (std::size_t seat = 0; seat < kMaxKarts; ++seat) {
        r.finalKarts[seat] = aliveKart(static_cast<float>(seat));
        for (std::size_t other = 0; other < kMaxKarts; ++other) {
            r.pairCooldown[seat][other] = static_cast<uint8_t>(seat < other ? seat * 8 + other : 0);
        }
    }
    return r;
}

// The pile-up as it would come out with identity i in seatsB[i] instead of seatsA[i]: the same karts and cooldowns,
// moved.
[[nodiscard]] PileUpRun reseated(const PileUpRun& run, const std::array<uint8_t, kMaxKarts>& seatsA,
                                 const std::array<uint8_t, kMaxKarts>& seatsB)
{
    PileUpRun moved = run;
    moved.finalKarts = {};
    moved.pairCooldown = {};
    for (std::size_t id = 0; id < kMaxKarts; ++id) {
        moved.finalKarts[seatsB[id]] = run.finalKarts[seatsA[id]];
        for (std::size_t other = 0; other < kMaxKarts; ++other) {
            moved.pairCooldown[seatsB[id]][seatsB[other]] = run.pairCooldown[seatsA[id]][seatsA[other]];
        }
    }
    return moved;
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

} // namespace

TEST_SUITE("sim/handling") {
TEST_CASE("--handling-test matches HandlingDef")
{
    const HandlingReport& r = report();
    MESSAGE("t95 " << r.zeroTo95PctS << " brake " << r.brakeDistance20M << " reverse " << r.reverseTopSpeed
                   << " radius " << r.turnRadius10M << " / " << r.turnRadius20M << " slip " << r.slip10 << " / "
                   << r.slip20 << " drift starts at " << r.driftStartSpeed);
    // ADR-003's table: 0 to 95% of top speed in 1.73 s, 6.2 m to stop from 20 m/s, reverse capped at 12 m/s, a turn
    // radius of 6.2 m at 10 m/s and 9.6 m at 20 m/s, and the slip that makes the drift emerge at speed.
    CHECK(nearlyEqual(r.zeroTo95PctS, 1.73f, 0.04f));
    CHECK(nearlyEqual(r.brakeDistance20M, 6.2f, 0.2f));
    CHECK(nearlyEqual(r.reverseTopSpeed, 12.0f, 0.1f));
    CHECK(nearlyEqual(r.turnRadius10M, 6.2f, 0.2f));
    CHECK(nearlyEqual(r.turnRadius20M, 9.6f, 0.3f));
    CHECK(nearlyEqual(r.slip10, 0.03f, 0.02f));
    CHECK(nearlyEqual(r.slip20, 0.62f, 0.05f));
    CHECK(r.driftStartSpeed > 10.0f);
    CHECK(r.driftStartSpeed < 20.0f);

    REQUIRE_FALSE(r.scenarios.empty());
    for (const auto& scenario : r.scenarios) {
        CAPTURE(scenario.first);
        CHECK(scenario.second);
    }
}

TEST_CASE("the report lists every criterion of Tasks 17 and 18, once each")
{
    const HandlingReport& r = report();
    REQUIRE(r.scenarios.size() == kScenarioNames.size());
    for (std::size_t i = 0; i < kScenarioNames.size(); ++i) {
        CHECK(r.scenarios[i].first == kScenarioNames[i]);
    }
}

TEST_CASE("the report's figures are the runners' own, for the same runs")
{
    // The mapping the review fixed: the ramp figures from runRamp at 20 m/s, the drop's from runDrop at 3 m, the
    // ledge pushes from runLedgePush at 10 and 20 m/s and the pile-up from runPileUp with the throttle held. Equal to
    // the bit, since each runner is pure, and anchored to S1's own figures (FINAL_default.log, ADR-003) so that a
    // report that took the wrong run would not agree with either.
    const HandlingReport& r = report();
    const HandlingDef h;
    const std::array<float, 3> s1Jump = {13.7f, 17.8f, 17.0f};
    for (int i = 0; i < 3; ++i) {
        const RampRun ramp = runRamp(provingGroundsWorld(), h, i, 20.0f);
        const auto k = static_cast<std::size_t>(i);
        CAPTURE(i);
        CHECK(r.rampJumpM[k] == ramp.jumpDist);
        CHECK(r.rampAirS[k] == ramp.airTime);
        CHECK(r.rampJumpM[k] == doctest::Approx(s1Jump[k]).epsilon(0.15));
        CHECK(r.rampAirS[k] > 0.5f);
    }
    const DropRun drop = runDrop(provingGroundsWorld(), h, 3.0f);
    CHECK(r.drop3mSettleS == drop.settle);
    CHECK(r.drop3mBounceM == drop.bounce);
    CHECK(r.drop3mSettleS <= 0.5f);
    CHECK(r.drop3mBounceM < 0.2f);

    const std::array<float, 2> s1Push = {8.16f, 11.86f};
    for (std::size_t i = 0; i < 2; ++i) {
        const LedgePushRun push = runLedgePush(provingGroundsWorld(), h, i == 0 ? 10.0f : 20.0f, false);
        CAPTURE(i);
        CHECK(r.ledgePushM[i] == push.pushDistance);
        CHECK(nearlyEqual(r.ledgePushM[i], s1Push[i], 0.05f));
    }
    const std::array<uint8_t, kMaxKarts> seats = kIdentitySeats;
    const PileUpRun pile = runPileUp(provingGroundsWorld(), h, true, seats);
    CHECK(r.pileUpResolveS == pile.resolveSeconds);
    CHECK(r.pileUpPeakSpeed == pile.maxSpeedAfter);
    CHECK(r.pileUpResolveS <= 0.5f);
    CHECK(nearlyEqual(r.pileUpPeakSpeed, 20.8f, 0.15f));
}

TEST_CASE("the JSON has one line per figure, two decimals and three for slip, and the timing only on request")
{
    const HandlingReport r = sampleReport();
    CHECK(toJson(r, false) == kSampleWithoutTiming);

    std::string withTiming(kSampleWithoutTiming.substr(0, kSampleWithoutTiming.size() - 3));
    withTiming += ",\n  \"us_per_tick\": 87.13\n}\n";
    CHECK(toJson(r, true) == withTiming);
}

TEST_CASE("a figure that was not measured prints as null, and a tiny negative one as zero, not as -0.00")
{
    HandlingReport r = sampleReport();
    r.driftStartSpeed = kNaN;
    r.rampJumpM[1] = std::numeric_limits<float>::infinity();
    r.drop3mBounceM = -0.0004f;
    r.slip10 = -0.0004f;
    r.usPerTickMean = kNaN;
    const std::string text = toJson(r, true);
    CHECK(text.find("\"drift_start_speed_ms\": null,") != std::string::npos);
    CHECK(text.find("\"ramp_jump_m\": [13.69, null, 17.02],") != std::string::npos);
    CHECK(text.find("\"drop_3m_bounce_m\": 0.00,") != std::string::npos);
    CHECK(text.find("\"slip_10\": 0.000,") != std::string::npos);
    CHECK(text.find("\"us_per_tick\": null\n") != std::string::npos);
    CHECK(text.find("nan") == std::string::npos);
    CHECK(text.find("inf") == std::string::npos);
    CHECK(text.find("-0") == std::string::npos);
}

TEST_CASE("a report with no scenarios prints an empty list")
{
    HandlingReport r = sampleReport();
    r.scenarios.clear();
    const std::string text = toJson(r, false);
    CHECK(text.find("  \"scenarios\": []\n}\n") != std::string::npos);
}

TEST_CASE("handling output is pinned")
{
    // Generated once, natively: build/dev/bin/kartrush --handling-test --no-timing > tests/fixtures/handling-test.json.
    // A changed number is a change to how the kart handles (ADR-003), or a deliberate change to the arithmetic
    // (ADR-002, Task 23), and then the new text is the one shown below.
    const std::string text = toJson(report(), false);
    const std::string pinned = readFixture("handling-test.json");
    INFO("computed here, in the fixture's format:\n" << text);
    CHECK(text.find("us_per_tick") == std::string::npos);
    CHECK_FALSE(text.empty());
    CHECK(text.back() == '\n');
#ifdef _WIN32
    // Tracked, not gated (ADR-002): Windows under Wine reports a difference from the Linux-generated text.
    WARN_MESSAGE(text == pinned, "TRACKED linux-vs-wine handling json: the text differs from the pinned one");
#else
    CHECK(text == pinned);
#endif
}

TEST_CASE("kartrush --handling-test exits 0 and prints the JSON, and --no-timing prints exactly the pinned text")
{
    const ToolRun& run = toolRun();
    CHECK(run.exitCode == 0);
    CHECK(run.timedText.find("\"us_per_tick\"") != std::string::npos);
    CHECK(timingFigure(run.timedText) > 0.0f);
    CHECK(withoutTiming(run.timedText) == toJson(run.report, false));

    // Under the sanitizers the flag's own run is left out (a full measurement takes about ten seconds there); the
    // broken-handling case below runs with it, and asserts that no timing line is printed.
#ifndef KR_SANITIZE
    std::string bare;
    const std::vector<std::string_view> noTiming = {"--no-timing"};
    REQUIRE(runHandlingTool(noTiming, HandlingDef{}, bare) == 0);
    CHECK(bare.find("us_per_tick") == std::string::npos);
    // A second, independent run agrees with the first, in every figure's text.
    CHECK(bare == withoutTiming(run.timedText));
#ifndef _WIN32
    const std::string pinned = readFixture("handling-test.json");
    CHECK(bare == pinned);
#endif
#endif
}

TEST_CASE("the tool refuses an argument it does not know, and prints nothing")
{
    for (const std::string_view bad : {"--no-timings", "--bogus", "no-timing"}) {
        CAPTURE(bad);
        std::string out = "untouched";
        const std::vector<std::string_view> args = {bad};
        CHECK(runHandlingTool(args, HandlingDef{}, out) == 2);
        CHECK(out.empty());
    }
}

TEST_CASE("every scenario criterion can fail: broken handlings, the tool exiting 1, and no default printed")
{
    // Four handlings that break different things, each with the criteria that it must fail, by their place in the
    // report: a spring too soft for the ramps, seams, bridge, walls, corner and pile-ups to come out right; no
    // kart-against-kart bumps, so that the pushes, pins and head-ons do not happen; no landing assist and a suspension
    // that bottoms out, so that the drop bounces and the box tiles of the seam lane cost speed; and a wall that takes
    // more of the speed on the mesh than on the box, with a downforce that costs the finest seam lane. Between them
    // they fail the 25 criteria that a handling can break (the four seat-order ones are about the simulation and not
    // the handling, and have their own case below). The tool still prints the JSON and exits 1; a figure that could not
    // be measured is null, and none of a run's defaults (1e9, 180 degrees, 99 s) is in it.
    struct Broken {
        HandlingDef h;
        std::vector<std::size_t> mustFail;
    };
    Broken soft{{}, {0, 1, 2, 3, 4, 5, 6, 8, 9, 10, 11, 12, 13, 14, 17, 18, 23, 24}};
    soft.h.springHz = 0.8f;
    Broken noBumps{{}, {15, 16, 17, 18, 19, 20, 21, 22, 24}};
    noBumps.h.jacobiIterations = 0;
    noBumps.h.bumpMinClosing = 100.0f;
    Broken noAssist{{}, {5, 7, 8}};
    noAssist.h.landingAssistTicks = 0;
    noAssist.h.maxCompression = 0.05f;
    Broken stiff{{}, {3, 11, 13}};
    stiff.h.wallPenalty = 0.2f;
    stiff.h.downforce = 3.0f;

    std::set<std::size_t> covered;
    for (const Broken* broken : {&soft, &noBumps, &noAssist, &stiff}) {
        covered.insert(broken->mustFail.begin(), broken->mustFail.end());
    }
    for (std::size_t i = 0; i + 4 < kScenarioNames.size(); ++i) {
        CAPTURE(kScenarioNames[i]);
        CHECK(covered.contains(i)); // the table itself leaves no criterion out
    }

    // Under the sanitizers one broken handling is run, not four (a full measurement takes about ten seconds there).
#ifdef KR_SANITIZE
    const std::array<const Broken*, 1> runs = {&stiff};
#else
    const std::array<const Broken*, 4> runs = {&soft, &noBumps, &noAssist, &stiff};
#endif
    const std::string pinned = readFixture("handling-test.json");
    const std::vector<std::string_view> noTiming = {"--no-timing"};
    for (const Broken* broken : runs) {
        std::string out;
        CHECK(runHandlingTool(noTiming, broken->h, out) == 1);
        for (const std::size_t i : broken->mustFail) {
            CAPTURE(kScenarioNames[i]);
            CHECK(failedInJson(out, kScenarioNames[i]));
        }
        CHECK(out.find("us_per_tick") == std::string::npos);
        CHECK(out.find("1000000000") == std::string::npos);
        CHECK(out.find("180.00") == std::string::npos);
        CHECK(out.find("99.00") == std::string::npos);
        CHECK(out != pinned);
        if (broken == &noBumps) {
            // No bump, so no contact for the push to be measured from: no distance to print, and it is not zero.
            CHECK(out.find("\"ledge_push_m\": [null, null],") != std::string::npos);
        }
    }
}

TEST_CASE("the several-kart criteria hold S1's thresholds exactly, and need the karts to be there")
{
    checkEdges(goodLedgePush(),
               {{"finite", [](LedgePushRun& r, bool in) { r.finite = in; }},
                {"contactTick", [](LedgePushRun& r, bool in) { r.contactTick = in ? 0 : -1; }},
                {"pushedOff", [](LedgePushRun& r, bool in) { r.pushedOff = in; }},
                {"flipped", [](LedgePushRun& r, bool in) { r.flipped = !in; }},
                {"target active", [](LedgePushRun& r, bool in) { r.finalKarts[0].active = in ? 1 : 0; }},
                {"pusher active", [](LedgePushRun& r, bool in) { r.finalKarts[1].active = in ? 1 : 0; }},
                {"target finite", [](LedgePushRun& r, bool in) { r.finalKarts[0].position.y = in ? 1.0f : kNaN; }}},
               [](const LedgePushRun& r) { return passes(r); });

    checkEdges(goodWallPin(),
               {{"finite", [](WallPinRun& r, bool in) { r.finite = in; }},
                {"contactTick", [](WallPinRun& r, bool in) { r.contactTick = in ? 0 : -1; }},
                {"pinnedPenetration", [](WallPinRun& r, bool in) { r.pinnedPenetration = in ? 0.0199f : 0.02f; }},
                {"pusherPenetration", [](WallPinRun& r, bool in) { r.pusherPenetration = in ? 0.0199f : 0.02f; }},
                {"tunnelled", [](WallPinRun& r, bool in) { r.tunnelled = !in; }},
                {"maxRise", [](WallPinRun& r, bool in) { r.maxRise = in ? 0.299f : 0.3f; }},
                {"maxTiltDeg", [](WallPinRun& r, bool in) { r.maxTiltDeg = in ? 29.9f : 30.0f; }},
                {"pinned active", [](WallPinRun& r, bool in) { r.finalKarts[0].active = in ? 1 : 0; }},
                {"pusher active", [](WallPinRun& r, bool in) { r.finalKarts[1].active = in ? 1 : 0; }}},
               [](const WallPinRun& r) { return passes(r); });

    checkEdges(goodHeadOn(),
               {{"finite", [](HeadOnRun& r, bool in) { r.finite = in; }},
                {"contactTick", [](HeadOnRun& r, bool in) { r.contactTick = in ? 0 : -1; }},
                {"tunnelled", [](HeadOnRun& r, bool in) { r.tunnelled = !in; }},
                {"bumps", [](HeadOnRun& r, bool in) { r.bumps = in ? 1 : 0; }},
                {"tunnelFixes", [](HeadOnRun& r, bool in) { r.tunnelFixes = in ? 1 : 0; }},
                {"maxPairPenetration", [](HeadOnRun& r, bool in) { r.maxPairPenetration = in ? 0.0199f : 0.02f; }},
                {"from -x active", [](HeadOnRun& r, bool in) { r.finalKarts[0].active = in ? 1 : 0; }},
                {"from +x active", [](HeadOnRun& r, bool in) { r.finalKarts[1].active = in ? 1 : 0; }}},
               [](const HeadOnRun& r) { return passes(r); });

    checkEdges(goodPileUp(),
               {{"finite", [](PileUpRun& r, bool in) { r.finite = in; }},
                {"firstContact", [](PileUpRun& r, bool in) { r.firstContact = in ? 0 : -1; }},
                {"resolveSeconds", [](PileUpRun& r, bool in) { r.resolveSeconds = in ? 0.5f : 0.5001f; }},
                {"maxSpeedAfter", [](PileUpRun& r, bool in) { r.maxSpeedAfter = in ? 25.0f : 25.001f; }},
                {"finalPairPenetration", [](PileUpRun& r, bool in) { r.finalPairPenetration = in ? 0.0199f : 0.02f; }},
                {"a kart missing", [](PileUpRun& r, bool in) { r.finalKarts[5].active = in ? 1 : 0; }},
                {"a kart not finite", [](PileUpRun& r, bool in) { r.finalKarts[7].velocity.x = in ? 1.0f : kNaN; }}},
               [](const PileUpRun& r) { return passes(r, HandlingDef{}); });

    // The speed limit is 1.25 times the handling's top speed, not 25.
    PileUpRun fast = goodPileUp();
    fast.maxSpeedAfter = 20.0f;
    HandlingDef slowKart;
    slowKart.topSpeed = 12.0f;
    CHECK(passes(fast, HandlingDef{}));
    CHECK_FALSE(passes(fast, slowKart));
    fast.maxSpeedAfter = 14.9f;
    CHECK(passes(fast, slowKart));
}

TEST_CASE("the seat-order criteria see a difference of one bit, and prove nothing if the seats did not change")
{
    const LedgePushRun push = goodLedgePush();
    LedgePushRun swapped = push;
    std::swap(swapped.targetSeat, swapped.pusherSeat);
    CHECK(sameWhenSeatsSwapped(push, swapped));
    CHECK_FALSE(sameWhenSeatsSwapped(push, push)); // the same seats: nothing was swapped
    LedgePushRun differs = swapped;
    differs.finalKarts[1].position.x = std::nextafter(differs.finalKarts[1].position.x, 100.0f);
    CHECK_FALSE(sameWhenSeatsSwapped(push, differs));
    differs = swapped;
    differs.pairCooldown = 1;
    CHECK_FALSE(sameWhenSeatsSwapped(push, differs));
    differs = swapped;
    differs.finalKarts[0].active = 0; // an empty slot against a kart
    CHECK_FALSE(sameWhenSeatsSwapped(push, differs));
    LedgePushRun empty = push;
    empty.finalKarts = {};
    LedgePushRun emptySwapped = empty;
    std::swap(emptySwapped.targetSeat, emptySwapped.pusherSeat);
    CHECK_FALSE(sameWhenSeatsSwapped(empty, emptySwapped)); // two empty slots are equal bytes and prove nothing

    const WallPinRun pin = goodWallPin();
    WallPinRun pinSwapped = pin;
    std::swap(pinSwapped.pinnedSeat, pinSwapped.pusherSeat);
    CHECK(sameWhenSeatsSwapped(pin, pinSwapped));
    CHECK_FALSE(sameWhenSeatsSwapped(pin, pin));
    pinSwapped.finalKarts[0].orientation.w = std::nextafter(pinSwapped.finalKarts[0].orientation.w, 0.0f);
    CHECK_FALSE(sameWhenSeatsSwapped(pin, pinSwapped));

    // The pile-up: identity i sat in seatsA[i] in the first run and in seatsB[i] in the second.
    const std::array<uint8_t, kMaxKarts> seatsA = {0, 1, 2, 3, 4, 5, 6, 7};
    const std::array<uint8_t, kMaxKarts> seatsB = {5, 2, 7, 0, 3, 6, 1, 4};
    const PileUpRun first = goodPileUp();
    const PileUpRun second = reseated(first, seatsA, seatsB);
    CHECK(sameWhenSeatsPermuted(first, seatsA, second, seatsB));
    CHECK_FALSE(sameWhenSeatsPermuted(first, seatsA, first, seatsA)); // nothing was permuted
    CHECK_FALSE(
        sameWhenSeatsPermuted(first, seatsA, first, seatsB)); // the second run's bytes are not where seatsB says
    PileUpRun moved = second;
    moved.finalKarts[3].velocity.z = std::nextafter(moved.finalKarts[3].velocity.z, 100.0f);
    CHECK_FALSE(sameWhenSeatsPermuted(first, seatsA, moved, seatsB));
    PileUpRun cooled = second;
    cooled.pairCooldown[seatsB[2]][seatsB[6]] = 9;
    CHECK_FALSE(sameWhenSeatsPermuted(first, seatsA, cooled, seatsB));
    PileUpRun gone = second;
    gone.finalKarts[seatsB[4]].active = 0;
    PileUpRun goneFirst = first;
    goneFirst.finalKarts[seatsA[4]].active = 0;
    CHECK_FALSE(sameWhenSeatsPermuted(goneFirst, seatsA, gone, seatsB)); // equal bytes, an empty slot in both
    // A seat list that is not a permutation of 0..7 is refused, and does not index out of range.
    const std::array<uint8_t, kMaxKarts> repeated = {5, 2, 7, 0, 3, 6, 1, 1};
    const std::array<uint8_t, kMaxKarts> outOfRange = {5, 2, 7, 0, 3, 6, 1, 9};
    CHECK_FALSE(sameWhenSeatsPermuted(first, seatsA, second, repeated));
    CHECK_FALSE(sameWhenSeatsPermuted(first, outOfRange, second, seatsB));
    // Where every kart and every cooldown is the same, any assignment of seats gives equal bytes: only the check of the
    // seat lists themselves can refuse, and it does, in either run, for a repeated seat and for one out of range.
    PileUpRun uniform = first;
    uniform.finalKarts.fill(aliveKart(1.0f));
    for (auto& row : uniform.pairCooldown) {
        row.fill(3);
    }
    CHECK(sameWhenSeatsPermuted(uniform, seatsA, uniform, seatsB));
    CHECK_FALSE(sameWhenSeatsPermuted(uniform, seatsA, uniform, repeated));
    CHECK_FALSE(sameWhenSeatsPermuted(uniform, repeated, uniform, seatsB));
}

TEST_CASE("the measurements give the same figures under a hostile MXCSR, and leave that thread's alone")
{
    // A thread of its own, with round-up and no flush-to-zero, builds its own world there and measures on it. The
    // report's figures are compared bit for bit, and not as text, because the arithmetic of the measurements' own (the
    // averages of the radius and the slip) is what the floating-point state changes, and two decimals would hide that.
    const std::vector<uint32_t> here = figuresOf(report());
    const std::vector<uint32_t> there = onThreadWithMxcsr(kHostileMxcsr, [] {
        const uint32_t entry = mxcsrSettings();
        std::vector<uint32_t> figures = figuresOf(runHandlingMeasurements(provingGroundsWorld(), HandlingDef{}));
        figures.push_back(mxcsrSettings() == entry ? 1u : 0u);
        return figures;
    });
    REQUIRE(there.size() == here.size() + 1);
    CHECK(there.back() == 1u);
    CHECK(std::equal(here.begin(), here.end(), there.begin()));
}
} // TEST_SUITE("sim/handling")
