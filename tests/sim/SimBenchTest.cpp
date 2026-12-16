// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// kartrush --bench-sim (Task 23): spike S1's bench method, the step and the 19-tick replay timed on S1's mixed
// scenario. These cases run the tool's smoke mode, or short runs, whose timings are not judged, so they check that
// every configuration runs to its end and passes the tool's own checks, not how fast it is: the timing gate is
// scripts/bench-sim.sh, run on a quiet machine. The tool prints its JSON to standard output, which a case cannot read
// back, so they judge it by its exit code: 0 when every row ran and each cap row ended with all 64 entities live, 1
// when one did not, 2 for a usage error. The cost levers' own cases are in WorldLeversTest.cpp (suite
// sim/world-levers).
#include "sim/Events.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/tools/BotHook.hpp"
#include "sim/tools/HeadlessTools.hpp"
#include "sim/tools/MixedScenario.hpp"
#include "sim/tools/ScriptedDriver.hpp"

#include <array>
#include <cstdint>
#include <doctest/doctest.h>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

using kr::test::provingGroundsWorld;
using namespace kr::sim;

namespace {

// runSimBench takes the arguments that follow --bench-sim.
[[nodiscard]] int bench(std::initializer_list<std::string_view> args)
{
    const std::vector<std::string_view> list(args);
    return runSimBench(list);
}

// R13's witness: the bench's cap row for `site`, stepped for `ticks` as the bench steps it (Task 15's scenario, the
// scripted drivers with fire off, Simulation::advance) but without the refill. The live entities at the end.
[[nodiscard]] uint32_t liveWithoutRefill(Site site, int ticks)
{
    Simulation simulation(provingGroundsWorld(), HandlingDef{});
    MixedScenarioOptions scenario;
    scenario.site = site;
    scenario.entities = kMaxEntities;
    setupMixedScenario(simulation.state(), simulation.handling(), scenario);
    std::vector<ScriptedDriver> drivers;
    for (uint8_t seat = 0; seat < kMaxKarts; ++seat) {
        drivers.push_back(mixedDriverFor(seat, site));
    }
    EventBuffer events;
    std::array<InputCmd, kMaxKarts> inputs{};
    for (int t = 0; t < ticks; ++t) {
        for (uint8_t seat = 0; seat < kMaxKarts; ++seat) {
            inputs[seat] = drivers[seat].think(simulation.state(), seat, simulation.state().tick);
        }
        events.clear();
        simulation.advance(inputs, events);
    }
    return simulation.state().entityCount;
}

// The bench's JSON for these arguments, through runSimBenchTo's sink, and its exit code.
struct BenchOutput {
    int code = -1;
    std::string json;
};
[[nodiscard]] BenchOutput benchTo(std::initializer_list<std::string_view> args, const BotFactory& bots)
{
    const std::vector<std::string_view> list(args);
    BenchOutput out;
    out.code = runSimBenchTo(list, [&out](std::string_view piece) { out.json += piece; }, bots);
    return out;
}

// How often a text occurs in another.
[[nodiscard]] size_t occurrences(const std::string& text, std::string_view what)
{
    size_t n = 0;
    for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) {
        ++n;
    }
    return n;
}

// A stand-in for bots::botFactory() (the tools never include bots/, P10): S1's scripted driver, firing every 15 ticks,
// and a record of every request and of the drivers' calls.
struct FakeBots {
    std::vector<BotRequest> requests;
    int calls = 0;
    [[nodiscard]] BotFactory factory()
    {
        return [this](const BotRequest& request) {
            requests.push_back(request);
            return SeatDriver([this, driver = mixedDriverFor(request.seat, Site::Open, 15)](
                                  const WorldState& w, uint8_t seat, Tick planTick) mutable {
                ++calls;
                return driver.think(w, seat, planTick);
            });
        };
    }
};

} // namespace

TEST_SUITE("sim/bench") {
TEST_CASE("--bench-sim --smoke runs every configuration, the stress row included, and exits 0")
{
    // No selection: the four gated rows (open/20, deck/20, open/64, deck/64) and the deck/64 stress row.
    CHECK(bench({"--smoke"}) == 0);
}

TEST_CASE("--site, --entities and --stress select the rows, and a selected row runs on its own")
{
    CHECK(bench({"--smoke", "--site", "open", "--entities", "20"}) == 0);
    CHECK(bench({"--smoke", "--site", "deck", "--entities", "64"}) == 0);
    CHECK(bench({"--smoke", "--stress"}) == 0);
}

TEST_CASE("the cap rows keep all 64 entities live over a run long enough for bouncers to fall (R13's refill)")
{
    // The kill height despawns a bouncer that falls off the proving grounds. The bench runs below reach 700 ticks on
    // the open site (600 warm-up and 100 timed) and 1,100 on the deck (600 and 500) before they count the live
    // entities, and the tool exits 1 if a cap row ends with fewer than 64: the refill is what keeps it at 0. The
    // witness steps the same scenario for the same ticks without the refill, and must lose bouncers: were the falls
    // ever to move past these horizons, it fails here, rather than letting the bench runs pass with nothing to refill.
    // Unscaled under the sanitizers: the falls have to happen.
    CHECK(liveWithoutRefill(Site::Open, 700) < kMaxEntities);
    CHECK(liveWithoutRefill(Site::Deck, 1100) < kMaxEntities);
    CHECK(bench({"--site", "open", "--entities", "64", "--ticks", "100", "--replays", "1"}) == 0);
    CHECK(bench({"--site", "deck", "--entities", "64", "--ticks", "500", "--replays", "1"}) == 0);
}

TEST_CASE("--weapons: open/64-weapons, v1's entities at every cap in a v1 combat match, keeps all 64 live (the refill)")
{
    // 600 warm-up ticks and 300 timed: a Tri-Rocket lives 186 ticks at most, so without the refill none of the 16 would
    // be left, and the tool would exit 1 for a cap row that ended below 64.
    const BenchOutput out = benchTo({"--weapons", "--ticks", "300", "--replays", "1"}, {});
    INFO(out.json);
    CHECK(out.code == 0);
    CHECK(occurrences(out.json, "\"config\": ") == 1);
    CHECK(out.json.find("\"config\": \"open/64-weapons\", \"site\": \"open\", \"karts\": 8, \"entities\": 64, "
                        "\"stress\": false, \"combat\": true") != std::string::npos);
    CHECK(out.json.find("\"live_entities_end\": 64") != std::string::npos);
    CHECK(out.json.find("\"refills\": 0,") == std::string::npos);
    // It is an open/64 row only.
    CHECK(bench({"--smoke", "--weapons", "--site", "deck"}) == 2);
    CHECK(bench({"--smoke", "--weapons", "--entities", "20"}) == 2);
    CHECK(bench({"--smoke", "--weapons", "--site", "open", "--entities", "64"}) == 0);
}

TEST_CASE("an argument it does not know, or a value it cannot use, is a usage error before anything runs")
{
    CHECK(bench({"--fast"}) == 2);
    CHECK(bench({"--site", "moon"}) == 2);
    CHECK(bench({"--site"}) == 2);
    CHECK(bench({"--entities", "30"}) == 2);
    CHECK(bench({"--entities", "64x"}) == 2);
    CHECK(bench({"--ticks", "0"}) == 2);
    CHECK(bench({"--ticks", "-5"}) == 2);
    CHECK(bench({"--replays", "0"}) == 2);
    CHECK(bench({"--replays"}) == 2);
    // The stress load is S1's 64 bouncers, so it has no 20-entity row.
    CHECK(bench({"--stress", "--entities", "20"}) == 2);
}

TEST_CASE("--phases needs the per-phase timers, which only a build with KR_SIM_PHASE_TIMERS has")
{
#ifdef KR_SIM_PHASE_TIMERS
    CHECK(bench({"--smoke", "--site", "deck", "--entities", "20", "--phases"}) == 0);
#else
    CHECK(bench({"--smoke", "--phases"}) == 2);
#endif
}
TEST_CASE("--bots: the open/bots7 row, seat 0 scripted and seats 1-7 normal bots from the factory, with the thinks "
          "timed apart from the step")
{
    FakeBots bots;
    const BenchOutput out = benchTo({"--bots", "--smoke"}, bots.factory());
    INFO(out.json);
    CHECK(out.code == 0);
    CHECK(occurrences(out.json, "\"config\": ") == 1);
    CHECK(out.json.find("\"config\": \"open/bots7\"") != std::string::npos);
    CHECK(out.json.find("\"combat\": true, \"bots\": 7") != std::string::npos);
    for (const char* key : {"\"think_p50_us\": null", "\"think_p95_us\": null", "\"think_p99_us\": null"}) {
        CHECK_MESSAGE(out.json.find(key) != std::string::npos, key);
    }
    REQUIRE(bots.requests.size() == 7);
    for (size_t i = 0; i < bots.requests.size(); ++i) {
        const BotRequest& r = bots.requests[i];
        CHECK(static_cast<size_t>(r.seat) == i + 1);
        CHECK(r.botMask == 0xFE);
        CHECK(r.level == BotLevel::Normal);
        CHECK(r.arena != nullptr);
        CHECK(r.rules.combat);
    }
    CHECK(bots.calls >= 7 * 30); // every timed tick asks the seven
    // The bots drove (review M2): the share of their timed inputs that are not neutral, not a timing, so even --smoke.
    const size_t at = out.json.find("\"bots_active\": ");
    REQUIRE(at != std::string::npos);
    CHECK(std::stod(out.json.substr(at + 15)) > 0.5);
}

TEST_CASE("open/bots7 reports idle bots as bots_active 0, so bench-sim.sh's floor fails a think gate they would pass "
          "(review M2)")
{
    const BotFactory idle = [](const BotRequest&) {
        return SeatDriver([](const WorldState&, uint8_t, Tick) { return InputCmd{}; });
    };
    const BenchOutput out = benchTo({"--bots", "--smoke"}, idle);
    INFO(out.json);
    CHECK(out.code == 0);
    CHECK(out.json.find("\"bots_active\": 0.0000") != std::string::npos);
}

TEST_CASE("with a factory and no selection the bench runs the seven rows and open/bots7; the seven are unchanged")
{
    FakeBots bots;
    const BenchOutput with = benchTo({"--smoke"}, bots.factory());
    CHECK(with.code == 0);
    CHECK(occurrences(with.json, "\"config\": ") == 8);
    CHECK(with.json.find("\"config\": \"open/bots7\"") != std::string::npos);
    CHECK(occurrences(with.json, "\"bots\": ") == 1);
    CHECK(occurrences(with.json, "\"think_p95_us\": ") == 1);

    const BenchOutput without = benchTo({"--smoke"}, {});
    CHECK(without.code == 0);
    CHECK(occurrences(without.json, "\"config\": ") == 7);
    CHECK(without.json.find("\"config\": \"open/64-weapons\"") != std::string::npos);
    CHECK(without.json.find("bots") == std::string::npos);
    CHECK(without.json.find("think_") == std::string::npos);
    // The seven rows print as they did: the text with the factory starts with the text without it, up to the last row.
    const size_t lastRow = without.json.rfind("\n    }\n");
    REQUIRE(lastRow != std::string::npos);
    CHECK(with.json.substr(0, lastRow) == without.json.substr(0, lastRow));
}

TEST_CASE("--bots without a factory is a usage error, and so is --bots with another kind of row")
{
    CHECK(bench({"--bots"}) == 2);
    CHECK(bench({"--bots", "--smoke"}) == 2);
    FakeBots bots;
    CHECK(benchTo({"--bots", "--combat", "--smoke"}, bots.factory()).code == 2);
    CHECK(benchTo({"--bots", "--site", "deck", "--smoke"}, bots.factory()).code == 2);
    CHECK(bots.requests.empty());
}
} // TEST_SUITE("sim/bench")
