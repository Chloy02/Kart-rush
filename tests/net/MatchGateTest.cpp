// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The M1 exit gates (Task 22b), in virtual time: whole loopback matches with the real server and the real clients,
// under lag and loss, held to the plan's budgets, corrections, resyncs, bandwidth and event integrity. The harness and
// its audits are Task 22a's (MatchHarness.hpp); this file only decides what a match must show.
//
// A gate that misses is a finding, not a test to retune: the provisional targets are reported with MESSAGE only, and a
// hard gate that fails is reported with its numbers, for the task that owns the code (the plan's Task FX).
//
// Under KR_SANITIZE (a Debug build, Jolt included) every case runs 5 s of match time with at most two clients, and the
// mixed runs use one client and one or two server seats (M5). The gates are the same; only the figures that need a long
// run to mean anything (a rate, a bandwidth range) are left to the full build.
#include "net/server/EventOutbox.hpp"
#include "net/tools/MatchAudit.hpp"
#include "net/tools/MatchHarness.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "sim/SimTypes.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <iomanip>
#include <set>
#include <sstream>
#include <string>

using namespace kr::net;
using kr::sim::Tick;

namespace kr::test {
namespace {

#ifdef KR_SANITIZE
constexpr bool kSanitized = true;
#else
constexpr bool kSanitized = false;
#endif

constexpr double kMatchSeconds = kSanitized ? 5.0 : 30.0;
constexpr double kLongSeconds = kSanitized ? 5.0 : 60.0;

struct Seats {
    int clients, serverSeats;
};
constexpr Seats kAllClients = kSanitized ? Seats{2, 0} : Seats{8, 0};
// The bots case plans 12 ticks ahead for every server seat; the sanitizer build keeps one client and two of them.
constexpr Seats kClientsAndBots = kSanitized ? Seats{1, 2} : Seats{4, 4};
constexpr Seats kClientsAndSomeBots = kSanitized ? Seats{1, 1} : Seats{4, 4};

// The profiles of the plan's table. The default of MatchRunOptions is 150 +- 20 ms RTT with 2% loss (ADR-005's netem
// profile); a flat one has the latency each way and nothing else.
MatchRunOptions options(Seats seats, double seconds, uint16_t firePressEveryTicks = kGatedFireCadenceTicks)
{
    MatchRunOptions o;
    o.clients = seats.clients;
    o.serverSeats = seats.serverSeats;
    o.seconds = seconds;
    o.firePressEveryTicks = firePressEveryTicks;
    o.seed = 1;
    return o;
}

void makeFlat(MatchRunOptions& o, uint32_t oneWayUs)
{
    o.up = o.down = LinkConditions{oneWayUs, 0, 0, 0};
}

// What every run has to be before its figures mean anything: all clients seated and synced, every link carrying
// packets, and a tick clock that ran for nearly all of the seconds (it starts when everyone is seated).
void requireLiveMatch(const MatchRunReport& r, const MatchRunOptions& o)
{
    const auto clients = static_cast<uint32_t>(o.clients);
    CHECK(r.clients == clients);
    CHECK(r.clientsSynced == clients);
    CHECK(r.silentLinkDirections == 0);
    CHECK(r.serverTicks <= static_cast<Tick>(o.seconds * 60));
    CHECK(r.serverTicks >= static_cast<Tick>((o.seconds - 1) * 60));
    CHECK(r.downKbpsPeak > 0);
    CHECK(r.upKbpsPeak > 0);
}

std::string yesNo(bool value)
{
    return value ? "true" : "false";
}

// A number with a fixed count of decimals: doctest's MESSAGE takes values to print, not stream manipulators.
std::string fixedStr(double value, int decimals)
{
    std::ostringstream s;
    s << std::fixed << std::setprecision(decimals) << value;
    return s.str();
}

// The figures of one run, on one line.
std::string figures(const MatchRunReport& r)
{
    std::ostringstream s;
    s << "down peak " << fixedStr(r.downKbpsPeak, 1) << " kbps, up peak " << fixedStr(r.upKbpsPeak, 1)
      << " kbps, replay P95 " << fixedStr(r.replayTicksP95, 1) << " ticks, correction P95 "
      << fixedStr(r.correctionP95Meters, 3) << " m, visible jumps " << fixedStr(r.visibleJumpsPer10s, 3)
      << " per 10 s; " << r.corrections << " corrections, " << r.resyncs << " resyncs, " << r.spuriousCorrections
      << " spurious, " << r.botGuesses << " bot guesses, " << r.skippedSnapshots << " skipped snapshots, "
      << r.oversizeFallbacks << " oversize fallbacks, " << r.deferredEvents << " deferred events, outbox high water "
      << r.pendingEventsHighWater << ", overflow " << r.eventOverflow << ", events agree " << yesNo(r.eventsAgree);
    return s.str();
}

// The provisional targets are reported and never gated (finding 23): a miss goes to the owner with its numbers.
std::string provisional(const MatchRunReport& r)
{
    std::ostringstream s;
    s << "provisionalTargetsMet() is " << yesNo(r.provisionalTargetsMet()) << ": correction P95 "
      << fixedStr(r.correctionP95Meters, 3) << " m against < 0.5, worst client's visible jumps "
      << fixedStr(r.visibleJumpsPer10s, 3) << " per 10 s against <= 1";
    return s.str();
}

// What the server counted per client link, for the failure message of a gate that an overflow or a lost join full set
// would trip: the harness reports these per client so that a miss is attributed (a lost join set shows as more than 8
// skipped snapshots, a clean join as about 4).
std::string serverSideOf(const MatchRunDetail& detail)
{
    std::ostringstream s;
    for (const MatchClientDetail& c : detail.clients) {
        s << "[seat " << static_cast<int>(c.seat) << ": skipped " << c.serverSide.skippedSnapshots << ", overflow "
          << c.serverSide.eventOverflow << ", outbox high water " << c.serverSide.pendingEventsHighWater << "] ";
    }
    return s.str();
}

// Bot guesses are counted per (client, tick, seat), so the rate is over clients x bots x ticks (M2).
double botGuessRate(const MatchRunReport& r, const MatchRunOptions& o)
{
    const double opportunities =
        static_cast<double>(o.clients) * static_cast<double>(o.serverSeats) * static_cast<double>(r.serverTicks);
    return opportunities > 0 ? static_cast<double>(r.botGuesses) / opportunities : 0.0;
}

// Every client's down peak is within the sustained ceiling, one by one: the report's own figure is the worst of them.
void checkEveryClientsDownPeak(const MatchRunDetail& detail)
{
    for (const MatchClientDetail& c : detail.clients) {
        INFO("seat " << static_cast<int>(c.seat));
        CHECK(c.downPackets > 0);
        CHECK(c.downKbpsPeak <= kDownKbpsGate);
        CHECK(c.upKbpsPeak <= kUpKbpsGate);
    }
}

// Case 4's run and its figures: one projectile per 15 ticks per seat at 150 +- 20 ms with 2% loss.
void sustainedDownGate(const std::string& label, Seats seats, const std::string& measuredIn22a)
{
    const MatchRunOptions o = options(seats, kMatchSeconds, kGatedFireCadenceTicks);
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(o, &detail);
    MESSAGE(label << ": downKbpsPeak " << fixedStr(r.downKbpsPeak, 1)
                  << " kbps against the 256 ceiling; Task 22a measured " << measuredIn22a
                  << " (the cadence15.py projection of 215-244 is superseded). " << figures(r));
    MESSAGE(label << ": " << provisional(r));
    const std::string attribution = label + ": " + serverSideOf(detail);
    INFO(attribution);
    INFO(figures(r));

    requireLiveMatch(r, o);
    CHECK(r.budgetsOk());
    CHECK(r.downKbpsPeak <= kDownKbpsGate);
    checkEveryClientsDownPeak(detail);
    REQUIRE(detail.clients.size() == static_cast<size_t>(o.clients));
    if (!kSanitized) {
        // Not vacuous. The gate is stated at one projectile per 15 ticks per seat, and that is what ran: events flow at
        // about 1.1 a tick (Task 22a). The count of events alone proves the cadence; there is no floor on the
        // bandwidth, which a planned ADR-004 remedy (delta-coded held inputs) may lower without any defect.
        CHECK(detail.serverEvents > r.serverTicks / 2);
    }
}

// Case 5's runs: one projectile per 2 ticks per seat, a stress run. `gateEvents` is the 8-client run's extra gates.
void fireSpamStress(const std::string& label, Seats seats, bool gateEvents)
{
    const MatchRunOptions o = options(seats, kMatchSeconds, 2);
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(o, &detail);
    // Reported in both: the stress figures, which are not gated as a whole (ADR-004). With bots on the server, the held
    // inputs of its seats crowd events out of a packet, so the 4 + 4 run reports what the 8-client run gates.
    const std::string attribution = label + ": " + serverSideOf(detail);
    MESSAGE(label << ": downKbpsPeak " << fixedStr(r.downKbpsPeak, 1)
                  << " kbps (a stress figure against the 256 ceiling), oversizeFallbacks " << r.oversizeFallbacks
                  << ", deferredEvents " << r.deferredEvents << ", eventOverflow " << r.eventOverflow
                  << ", eventsAgree " << yesNo(r.eventsAgree) << ", pendingEventsHighWater " << r.pendingEventsHighWater
                  << " (gate " << kOutboxHighWaterGate << "), " << detail.serverEvents << " server events in "
                  << r.serverTicks << " ticks. " << figures(r) << ". " << attribution);
    INFO(attribution);
    INFO(figures(r));

    // Gated in both runs.
    requireLiveMatch(r, o);
    CHECK(r.resyncs == 0);
    CHECK(r.oversizePackets == 0);
    CHECK(r.eventsDropped == 0);
    CHECK(r.spuriousCorrections == 0);
    CHECK(r.ownerThreadViolations == 0);
    if (!kSanitized) {
        // Not vacuous: at 2 ticks per press every seat spawns about once per 2 ticks, so about 8 events a tick (Task
        // 22a measured 8.0 to 8.3).
        CHECK(detail.serverEvents > r.serverTicks * 4);
    }
    if (gateEvents) {
        // Gated in the 8-client run only (Major 1). 192 is three quarters of the outbox's 256: it fails well before an
        // overflow does.
        CHECK(r.eventOverflow == 0);
        CHECK(r.eventsAgree);
        CHECK(r.pendingEventsHighWater <= static_cast<size_t>(kOutboxHighWaterGate));
    }
}

} // namespace
} // namespace kr::test

using namespace kr::test;

TEST_SUITE("net/integration") {
TEST_CASE("the virtual match is reproducible: eight clients for 60 s stay within every budget, and two runs agree")
{
    const MatchRunOptions o = options(kAllClients, kLongSeconds);
    MatchRunDetail detail;
    const MatchRunReport a = runLoopbackMatch(o, &detail);
    const MatchRunReport b = runLoopbackMatch(o);
    // The provisional targets (finding 23): reported, never gated. A miss goes to the owner with these numbers.
    MESSAGE(o.clients << " clients, " << o.seconds << " s, 150 +- 20 ms, 2% loss: " << provisional(a));
    MESSAGE(figures(a));
    const std::string attribution = serverSideOf(detail);
    INFO(attribution);
    INFO(figures(a));

    requireLiveMatch(a, o);
    CHECK(a.budgetsOk());
    CHECK(a.resyncs == 0);
    CHECK(a.spuriousCorrections == 0);
    CHECK(a.eventsAgree);
    CHECK(a.oversizePackets == 0);
    CHECK(a.eventOverflow == 0);
    CHECK(a.eventsDropped == 0);
    CHECK(a.ownerThreadViolations == 0);
    // The whole report, to the last digit: the JSON has every figure of it.
    CHECK(a.toJson() == b.toJson());
    CHECK(b.budgetsOk());
    // Not vacuous: the players were played, and corrected now and then (a guessed input of another seat).
    CHECK(a.corrections > 0);
    CHECK(detail.serverEvents > 0);
}

TEST_CASE("bots planned 12 ticks ahead are never mispredicted on a stable link")
{
    // Flat 60 ms each way: no jitter, no loss. The brains plan 12 ticks ahead, which is more than the link's lead. The
    // plan names no fire cadence for this case; it runs at the gated one (15), as cases 1 and 3 do, so that events flow
    // (the stable-link zero also holds at the other cadences, by the review's sweep).
    MatchRunOptions stable = options(kClientsAndBots, kMatchSeconds, kGatedFireCadenceTicks);
    makeFlat(stable, 60'000);
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(stable, &detail);
    MESSAGE(stable.clients << " clients + " << stable.serverSeats << " bots, flat 60 ms each way: " << r.botGuesses
                           << " bot guesses. " << figures(r));
    INFO(figures(r));

    requireLiveMatch(r, stable);
    CHECK(r.botGuesses == 0);
    CHECK(r.budgetsOk());

    // Not vacuous: the audit looked at every tick of every client, from the start of its log, with the bots' seats
    // marked, and it does see a guess where one is made: another client's input, which no brain plans, is guessed.
    const auto botMask = static_cast<uint8_t>((1u << stable.serverSeats) - 1);
    CHECK(detail.audit.serverDrivenSeats == botMask);
    REQUIRE(detail.audit.clients.size() == static_cast<size_t>(stable.clients));
    bool humanGuessSeen = false;
    for (const AuditInput::Client& c : detail.audit.clients) {
        std::set<Tick> ticks;
        for (const kr::net::TickLogEntry& entry : c.ticks) {
            ticks.insert(entry.tick);
            const auto otherHumans = static_cast<uint8_t>(~botMask & ~(1u << c.seat));
            humanGuessSeen = humanGuessSeen || (entry.guessedSeats & otherHumans) != 0;
        }
        // From tick 0 and without a gap: a client's log holds ticks 0 to a little past the server's last (the client
        // runs ahead), so it has at least as many distinct ticks as the server ran.
        REQUIRE(!ticks.empty());
        CHECK(*ticks.begin() == 0);
        CHECK(ticks.size() >= r.serverTicks);
    }
    if (stable.clients > 1) {
        CHECK(humanGuessSeen);
    }

    // The same seats at 150 +- 20 ms with 2% loss: reported. The rate is over clients x bots x ticks.
    const MatchRunOptions rough = options(kClientsAndBots, kMatchSeconds, kGatedFireCadenceTicks);
    const MatchRunReport l = runLoopbackMatch(rough);
    MESSAGE(rough.clients << " clients + " << rough.serverSeats << " bots, 150 +- 20 ms and 2% loss: " << l.botGuesses
                          << " bot guesses in " << l.serverTicks << " ticks, a rate of "
                          << fixedStr(botGuessRate(l, rough) * 100.0, 3) << "% per (client, bot, tick). "
                          << figures(l));
    INFO(figures(l));
    // Reported only (the plan, M2): the count is a handful of bursts, one lost relay at a time, so it is no gate. That
    // the audit sees a guess at all is shown by the stable link's other clients' guessed inputs above.
    requireLiveMatch(l, rough);
}

TEST_CASE("a match completes at 250 ms RTT")
{
    // 125 ms each way and nothing else: the replay is exactly 18 ticks (RTT_ticks + lead), one under the gate's 19.
    MatchRunOptions o = options(kAllClients, kMatchSeconds);
    makeFlat(o, 125'000);
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(o, &detail);
    MESSAGE(o.clients << " clients, " << o.seconds << " s, 250 ms flat: " << provisional(r) << "; " << figures(r)
                      << ". Task 22a measured replay P95 18.0 and 0.336 visible jumps per 10 s at 8 clients.");
    const std::string attribution = serverSideOf(detail);
    INFO(attribution);
    INFO(figures(r));

    requireLiveMatch(r, o);
    CHECK(r.budgetsOk());
    CHECK(r.replayTicksP95 <= kReplayTicksP95Gate);
    CHECK(r.resyncs == 0);
    CHECK(r.spuriousCorrections == 0);
    CHECK(r.eventsAgree);
    // Not vacuous: there were replays to measure, and they were as long as the link makes them.
    CHECK(r.corrections > 0);
    CHECK(r.replayTicksP95 > 10);
}

TEST_CASE("the sustained down gate: one projectile per 15 ticks per seat stays within 256 kbps for every client")
{
    // 8 clients, then 4 clients and 4 server seats. ADR-004's sustained ceiling is 256 kbps, gated at this cadence.
    sustainedDownGate("8 clients", kAllClients, "189.2 kbps at 30 s and 191.5 kbps at 180 s");
    sustainedDownGate("4 clients + 4 server seats", kClientsAndSomeBots, "194.9 kbps at 30 s");
}

TEST_CASE("fire-spam stress: a projectile every 2 ticks per seat keeps its caps, events and packet limit")
{
    // 8 clients, then 4 clients and 4 server seats. The bandwidth is a stress figure (ADR-004), so the run does not
    // call budgetsOk() as a whole.
    fireSpamStress("8 clients", kAllClients, true);
    fireSpamStress("4 clients + 4 server seats", kClientsAndSomeBots, false);
}
} // TEST_SUITE("net/integration")
