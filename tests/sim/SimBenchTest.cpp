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
#include "sim/tools/HeadlessTools.hpp"
#include "sim/tools/MixedScenario.hpp"
#include "sim/tools/ScriptedDriver.hpp"

#include <array>
#include <cstdint>
#include <doctest/doctest.h>
#include <initializer_list>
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
} // TEST_SUITE("sim/bench")
