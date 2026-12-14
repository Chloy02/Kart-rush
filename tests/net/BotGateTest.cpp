// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The bot net gate (M4 Task 6; D18): one client (scripted, firing every 15 ticks) and seven normal bots on the server,
// combat, at 150 +- 20 ms RTT with 2% loss, seed 1: a 60 s run with a 45 s match. budgetsOk() covers the bandwidth
// (down <= 256 kbps), the events and standings agreeing, and D15's bot budgets. Bot guesses, false wrecks and the
// bots' input repeat are reported. Under KR_SANITIZE (a Debug build, Jolt included) a 20 s run with a 15 s match.
#include "bots/BotFactory.hpp"
#include "net/tools/MatchHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/tools/BotHook.hpp"

#include <cstdint>
#include <doctest/doctest.h>

using namespace kr::net;

namespace {

#ifdef KR_SANITIZE
constexpr bool kSanitized = true;
#else
constexpr bool kSanitized = false;
#endif

constexpr double kRunSeconds = kSanitized ? 20.0 : 60.0, kMatchSeconds = kSanitized ? 15.0 : 45.0;

} // namespace

TEST_SUITE("net/bot-gate") {
TEST_CASE("the bot net gate: one client and seven normal bots at 150 +- 20 ms with 2% loss pass budgetsOk() (D18)")
{
    MatchRunOptions o; // 150 +- 20 ms, 2% loss: the default links
    o.clients = 1;
    o.serverSeats = 7;
    o.seconds = kRunSeconds;
    o.firePressEveryTicks = kGatedFireCadenceTicks;
    o.seed = 1;
    o.rules.combat = true;
    o.rules.matchTicks = static_cast<uint32_t>(kMatchSeconds * kr::sim::kTickHz);
    o.botLevel = kr::sim::BotLevel::Normal;
    o.bots = kr::bots::botFactory();
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(o, &detail);
    const double falseRate =
        r.predictedWrecks == 0 ? 0.0 : static_cast<double>(r.cancelledWrecks) / static_cast<double>(r.predictedWrecks);
    MESSAGE("1 client + 7 normal bots, a "
            << kMatchSeconds << " s match in " << kRunSeconds << " s: down peak " << r.downKbpsPeak << " kbps, up peak "
            << r.upKbpsPeak << " kbps; bot guesses " << r.botGuesses << "; false wrecks " << r.cancelledWrecks << " of "
            << r.predictedWrecks << " (" << falseRate * 100.0 << "%); bot input repeat " << r.botInputRepeat << "; "
            << r.botKills << " bot kills (" << r.botKillsPerMinute << " per minute), stuck at most "
            << r.botMaxStuckSeconds << " s, fewest pickups " << r.botMinPickups);
    INFO(r.toJson());
    CHECK(r.botSeats == 7);
    CHECK(r.clientsSynced == 1);
    CHECK(r.serverTicks >= o.rules.matchTicks + kEventAuditHorizonTicks);
    CHECK(r.downKbpsPeak <= kDownKbpsGate);
    CHECK(r.eventsAgree);
    CHECK(r.standingsAgree);
    CHECK(r.botBudgetsOk());
    CHECK(r.budgetsOk());
}
} // TEST_SUITE("net/bot-gate")
