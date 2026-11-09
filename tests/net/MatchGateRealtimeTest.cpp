// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The M1 exit gate on the wall clock (Task 22b): eight predicted clients, each on its own 150 +- 20 ms link with 2%
// loss, against the match server on its own thread. The test thread pumps the clients every millisecond; the server
// runs itself at 60 Hz on the steady clock. It takes half a minute of real time, so it runs only through ctest at an
// integration point where nothing else loads the machine (tests/support/Realtime.hpp, rule C4). The virtual-time half
// of the gates is MatchGateTest.cpp.
#include "net/tools/MatchHarness.hpp"
#include "support/Realtime.hpp"

#include <doctest/doctest.h>
#include <iomanip>
#include <sstream>
#include <string>

using namespace kr::net;

TEST_SUITE("realtime/integration") {
TEST_CASE("eight predicted clients on a threaded server at 150 ms RTT with loss")
{
    KR_REALTIME_ONLY();
    MatchRunOptions o; // the default links are 150 +- 20 ms RTT with 2% loss (ADR-005's netem profile)
    o.realtime = true;
    o.firePressEveryTicks = kGatedFireCadenceTicks; // the cadence the sustained bandwidth gate is stated at
    o.seed = 1;
#ifdef KR_SANITIZE
    // The sanitizer build is Debug, Jolt included: the server cannot hold 60 Hz, so this run asserts only that the
    // match completes, that the thread stops cleanly and that no physics query ran off its thread (M5). No budgetsOk(),
    // no tick tolerance.
    o.clients = 2;
    o.seconds = 5;
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(o, &detail);
    CHECK(r.serverTicks > 0);
    CHECK(r.clients == 2);
    CHECK(r.ownerThreadViolations == 0);
    CHECK(detail.clients.size() == 2);
#else
    o.clients = 8;
    o.seconds = 30; // from the server's first tick, once all eight are seated
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(o, &detail);

    // 60 ticks a second for 30 s is 1,800, to within 1%: the thread kept 60 Hz with eight clients attached.
    CHECK(r.serverTicks >= 1800 - 18);
    CHECK(r.serverTicks <= 1800 + 18);
    CHECK(r.clients == 8);
    CHECK(r.clientsSynced == 8);
    CHECK(r.silentLinkDirections == 0);
    CHECK(r.ownerThreadViolations == 0);
    std::ostringstream attribution;
    for (const MatchClientDetail& c : detail.clients) {
        attribution << "[seat " << static_cast<int>(c.seat) << ": skipped " << c.serverSide.skippedSnapshots
                    << ", overflow " << c.serverSide.eventOverflow << ", outbox high water "
                    << c.serverSide.pendingEventsHighWater << "] ";
    }
    const std::string perClient = attribution.str();
    INFO(perClient);
    INFO(r.toJson());
    CHECK(r.budgetsOk());

    // The provisional targets are reported, never gated (finding 23). The run's figures are not reproducible.
    std::ostringstream targets;
    targets << std::fixed << std::setprecision(3) << "provisionalTargetsMet() is "
            << (r.provisionalTargetsMet() ? "true" : "false") << ": correction P95 " << r.correctionP95Meters
            << " m against < 0.5, worst client's visible jumps " << r.visibleJumpsPer10s
            << " per 10 s against <= 1; down peak " << r.downKbpsPeak << " kbps, up peak " << r.upKbpsPeak
            << " kbps, replay P95 " << r.replayTicksP95 << " ticks, " << r.serverTicks << " server ticks, " << r.resyncs
            << " resyncs, " << r.stalls << " stalls, outbox high water " << r.pendingEventsHighWater << ". "
            << perClient;
    MESSAGE(targets.str());
#endif
}
} // TEST_SUITE("realtime/integration")
