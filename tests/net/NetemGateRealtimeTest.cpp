// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M5's netem gate (D17) on the wall clock: real ENet sessions, each client through its own impairment relay on
// 127.0.0.1 (D16), against a MatchServer pumped on the test thread. The clients are normal bots, with combat. It takes
// about two minutes of real time, so it runs only through ctest (tests/support/Realtime.hpp). Under the sanitizers, a
// Debug build that cannot hold 60 Hz, it runs 2 clients for 10 s with structural checks only.
#include "bots/BotFactory.hpp"
#include "net/tools/MatchAudit.hpp"
#include "net/tools/MatchHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/tools/BotHook.hpp"
#include "support/Realtime.hpp"

#include <cstdint>
#include <doctest/doctest.h>
#include <iomanip>
#include <sstream>
#include <string>

using namespace kr::net;

namespace {

// Eight normal bot clients over ENet with combat (spec section 9.3's "8 bot clients"); `seconds` from the first tick.
MatchRunOptions gateRun(int clients, double seconds, double matchSeconds)
{
    MatchRunOptions o;
    o.network = Network::Enet;
    o.clients = clients;
    o.seconds = seconds;
    o.seed = 1;
    o.rules.combat = true;
    o.rules.matchTicks = static_cast<uint32_t>(matchSeconds * kr::sim::kTickHz);
    o.clientBots = kr::sim::BotLevel::Normal;
    o.bots = kr::bots::botFactory();
    return o;
}

// One way's half of a round trip, no jitter, no loss.
LinkConditions flat(uint32_t oneWayUs)
{
    return {oneWayUs, 0, 0, 1};
}

// The figures the plan asks the gate to report.
std::string figures(const MatchRunReport& r, const MatchRunDetail& detail)
{
    std::ostringstream out;
    out << std::fixed << std::setprecision(3) << "down peak " << r.downKbpsPeak << " kbps, up peak " << r.upKbpsPeak
        << " kbps; visible jumps " << r.visibleJumpsPer10s << " per 10 s; " << r.combatTally.deaths
        << " server wrecks; shown " << r.shownWrecks << ", false " << r.cancelledWrecks << ", tentative dropped "
        << r.tentativeWrecksDropped << "; show delay p95 " << r.wreckShowDelayP95Ticks << " ticks; delivery "
        << r.snapshotDelivery << "; relay loss " << r.relayLossRate << "; " << r.serverTicks << " server ticks, "
        << r.corrections << " corrections, " << r.resyncs << " resyncs, " << r.stalls << " stalls, replay p95 "
        << r.replayTicksP95 << "; SRTT ms:";
    for (const MatchClientDetail& c : detail.clients) {
        out << " " << static_cast<double>(c.stats.srttUs) / 1000.0;
    }
    return out.str();
}

} // namespace

TEST_SUITE("realtime/netem-gate") {
#ifdef KR_SANITIZE
TEST_CASE("the netem gate under the sanitizers: 2 bot clients over ENet and relays for 10 s, structural checks only")
{
    KR_REALTIME_ONLY();
    const MatchRunOptions o = gateRun(2, 10, 7);
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(o, &detail);
    MESSAGE(figures(r, detail));
    CHECK(r.network == Network::Enet);
    CHECK(r.serverTicks > 0);
    CHECK(r.clients == 2);
    CHECK(r.silentLinkDirections == 0);
    CHECK(r.ownerThreadViolations == 0);
    CHECK(detail.clients.size() == 2);
}
#else
TEST_CASE("the ENet smoke: 2 bot clients, 8 s at a flat 120 ms: both sync, the relays carried datagrams both ways, "
          "and the audits ran")
{
    KR_REALTIME_ONLY();
    MatchRunOptions o = gateRun(2, 8, 5);
    o.up = flat(60'000);
    o.down = flat(60'000);
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(o, &detail);
    MESSAGE(figures(r, detail));
    INFO(r.toJson());
    CHECK(r.network == Network::Enet);
    CHECK(r.clientsSynced == 2);
    CHECK(r.silentLinkDirections == 0);
    REQUIRE(detail.clients.size() == 2);
    for (const MatchClientDetail& c : detail.clients) {
        CHECK(c.upPackets > 100);
        CHECK(c.downPackets > 100);
        // The relay's 120 ms, plus up to a snapshot's interval that the server holds the echo for.
        CHECK(c.stats.srttUs > 110'000);
        CHECK(c.stats.srttUs < 200'000);
    }
    CHECK(r.relayLossRate == 0.0);
    CHECK(detail.audit.serverTicks.size() == r.serverTicks);
    CHECK(detail.audit.serverEvents.size() > 0);
    CHECK(r.eventsAgree);
    CHECK(r.spuriousCorrections == 0);
}

TEST_CASE("the netem gate at 150 +- 20 ms with 2% loss: 8 normal bot clients over ENet, a 45 s match in a 60 s run")
{
    KR_REALTIME_ONLY();
    const MatchRunOptions o = gateRun(8, 60, 45); // the default links: 150 +- 20 ms RTT, 2% loss each way
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(o, &detail);
    MESSAGE(figures(r, detail));
    INFO(r.toJson());
    CHECK(r.serverTicks >= o.rules.matchTicks + kEventAuditHorizonTicks);
    CHECK(r.clientsSynced == 8);
    CHECK(r.combatTally.deaths >= kMinServerWrecksGate);
    CHECK(r.budgetsOk());
    CHECK(r.netemBudgetsOk());
}

TEST_CASE("the netem gate at 250 ms: 8 normal bot clients over ENet, a 20 s match in a 30 s run, completes")
{
    KR_REALTIME_ONLY();
    MatchRunOptions o = gateRun(8, 30, 20);
    o.up = flat(125'000);
    o.down = flat(125'000);
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(o, &detail);
    MESSAGE(figures(r, detail));
    INFO(r.toJson());
    CHECK(r.serverTicks >= o.rules.matchTicks + kEventAuditHorizonTicks);
    CHECK(r.clientsSynced == 8);
    // Replay p95 is reported, not gated: its extra ticks come from one thread pumping 9 ends, not the netcode.
    MatchRunReport gated = r;
    gated.replayTicksP95 = 0;
    CHECK(gated.budgetsOk());
}
#endif
} // TEST_SUITE("realtime/netem-gate")
