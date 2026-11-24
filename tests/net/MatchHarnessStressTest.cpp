// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The loopback match harness (Task 22a), the cases that push a match to an edge: a link that loses half of everything,
// bots against a client, a server-side soak, and a client that is never sent a snapshot. They check that the audit and
// the report see what a real match does there. The rest of the harness's cases are MatchHarnessTest.cpp.
#include "net/server/EventOutbox.hpp"
#include "net/tools/MatchAudit.hpp"
#include "net/tools/MatchHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/KartState.hpp"

#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <vector>

using namespace kr::net;
using kr::sim::Tick;

namespace kr::test {
namespace {

// The sanitizer build is Debug, Jolt included: its matches are shorter, and they assert the same things (M5).
#ifdef KR_SANITIZE
constexpr double kRunSeconds = 2;
#else
constexpr double kRunSeconds = 5;
#endif

// The sustained gate's cadence, one projectile per 15 ticks per seat: events from the first second on.
MatchRunOptions twoClients()
{
    MatchRunOptions o;
    o.clients = 2;
    o.seconds = kRunSeconds;
    o.seed = 1;
    o.firePressEveryTicks = kGatedFireCadenceTicks;
    return o;
}

} // namespace
} // namespace kr::test

using namespace kr::test;

TEST_SUITE("net/harness") {
TEST_CASE("the audit on a real run finds nothing wrong; one whose window ran on the server's inputs is found")
{
    // Half of every packet lost, each way: snapshots arrive in long windows, so the clients' prediction has to run on
    // guessed inputs and now and then misses the server's state, which a clean link does not make it do.
    MatchRunOptions harsh = twoClients();
    harsh.up.lossPerMille = harsh.down.lossPerMille = 500;
    harsh.seconds =
        4; // a 2 s run is too short to see a correction move the own kart, and a longer one costs the sanitizers
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(harsh, &detail);
    const AuditResult clean = auditMatch(detail.audit);
    CHECK(clean.spuriousCorrections == 0);
    CHECK(clean.eventsAgree); // even mispredicted events are cancelled, and the server's are all confirmed
    CHECK(clean.spuriousCorrections == r.spuriousCorrections);
    CHECK(clean.excludedWindows == r.excludedWindows);
    // The report's percentiles are the pooled figures of these corrections, here with a spread (a clean link's are 0).
    std::vector<float> meters, lengths;
    for (const MatchClientDetail& c : detail.clients) {
        meters.insert(meters.end(), c.stats.localCorrectionMeters.begin(), c.stats.localCorrectionMeters.end());
        for (const uint32_t length : c.replayLengths) {
            lengths.push_back(static_cast<float>(length));
        }
    }
    CHECK(r.correctionP95Meters == percentile95(meters));
    CHECK(r.correctionP95Meters > 0);
    CHECK(r.replayTicksP95 == percentile95(lengths));

    // A StateMismatch is a misprediction when the client guessed another seat's input wrong. Make every such window of
    // the log one that ran on the server's own inputs, as a client with a determinism bug would have, and the audit has
    // to call each of them spurious: this is the check that it can fail on real logs.
    AuditInput tampered = detail.audit;
    uint32_t windows = 0;
    for (AuditInput::Client& client : tampered.clients) {
        for (const ReconcileRecord& rec : client.reconciles) {
            if (rec.trigger != ReplayTrigger::StateMismatch) {
                continue;
            }
            ++windows;
            for (Tick t = rec.previousSnapshotTick; t < rec.snapshotTick; ++t) {
                const ServerTickRecord& server = tampered.serverTicks.at(t);
                TickLogEntry entry = client.ticks.back();
                for (const TickLogEntry& e : client.ticks) {
                    if (e.tick == t) {
                        entry = e;
                    }
                }
                for (size_t seat = 0; seat < entry.used.size(); ++seat) {
                    entry.used[seat] = server.applied[seat].cmd;
                }
                entry.tick = t;
                entry.occupiedSeats = server.occupiedSeats;
                client.ticks.push_back(entry); // the last entry for a tick stands
            }
        }
    }
    INFO("StateMismatch windows tampered with: ", windows);
    CHECK(windows > 0); // a run with no StateMismatch would prove nothing here
    const AuditResult found = auditMatch(tampered);
    CHECK(found.spuriousCorrections == windows);
    CHECK(found.excludedWindows == 0);
}

TEST_CASE("one client against two server-driven seats: the bots' inputs are guessed, and the match still holds")
{
    MatchRunOptions o;
    o.clients = 1;
    o.serverSeats = 2;
    o.seconds = kRunSeconds;
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(o, &detail);
    CHECK(r.clientsSynced == 1);
    CHECK(r.budgetsOk());
    CHECK(r.botGuesses > 0);
    CHECK(detail.audit.serverDrivenSeats == 0b0000'0011);
    REQUIRE(detail.clients.size() == 1);
    CHECK(detail.clients[0].seat == 2); // the brains took seats 0 and 1
    // The server's figures for this client are found by its seat: the one entry is not "entry 2", and not a brain's.
    CHECK(detail.clients[0].serverSide.seat == 2);
    CHECK(detail.clients[0].serverSide.relays > 0);
    REQUIRE(detail.serverFinal.has_value());
    for (uint8_t seat = 0; seat < 3; ++seat) {
        CHECK(detail.serverFinal->karts[seat].active == 1);
    }
    CHECK(detail.serverFinal->karts[3].active == 0);
}

TEST_CASE("eight server-driven seats and no client: a server-side soak, with no client to fail")
{
    MatchRunOptions o;
    o.clients = 0;
    o.serverSeats = 8;
    o.seconds = 12; // 700 ticks: long enough for the herding to turn every kart back, and cheap with no client
    o.firePressEveryTicks = kGatedFireCadenceTicks;
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(o, &detail);
    CHECK(r.clients == 0);
    CHECK(r.serverTicks >= static_cast<Tick>((o.seconds - 0.1) * 60)); // no join to wait for: it starts at once
    CHECK(r.budgetsOk());
    CHECK(r.eventsAgree);
    CHECK(r.eventsDropped == 0);
    CHECK(r.downKbpsPeak == 0);
    CHECK(detail.serverEvents > 0);
    REQUIRE(detail.serverFinal.has_value());
    for (const kr::sim::KartState& kart : detail.serverFinal->karts) {
        CHECK(kart.active == 1);
    }
    // The herding loop closes with brains that plan 12 ticks late: the worst the open site reaches is 36.4 m, and 50 m
    // is the bound (a loop that did not close is hundreds of metres out by now). They did wander: past the 14 m radius.
    CHECK(detail.farthestFromCentreM < 50.0f);
    CHECK(detail.farthestFromCentreM > 14.0f);
}

TEST_CASE("a client that receives no snapshot while seven brains fire every other tick overflows its outbox, and the "
          "report says so")
{
    MatchRunOptions o;
    o.clients = 1;
    o.serverSeats = 7;
    o.firePressEveryTicks = 2;  // about 8 events a tick, 480 a second: more than the outbox's capacity of 256
    o.down.lossPerMille = 1000; // every snapshot and relay lost, so nothing is ever acknowledged (Welcome is reliable)
    o.seconds = 2.5;            // past the client's 2 s of silence, so that it counts a stall too
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(o, &detail);
    REQUIRE(detail.clients.size() == 1);
    const ClientLinkStats& link = detail.clients[0].serverSide;
    // The figures the plan's fire-spam gates read: the report carries what the server counted for the client, not
    // zeros. Counts are not pinned, only that it overflowed and the outbox sat at its capacity.
    CHECK(link.eventOverflow > 0);
    CHECK(r.eventOverflow == link.eventOverflow);
    CHECK(link.pendingEventsHighWater == static_cast<size_t>(kOutboxCapacity));
    CHECK(r.pendingEventsHighWater == static_cast<size_t>(kOutboxCapacity));
    CHECK(r.skippedSnapshots == link.skippedSnapshots);
    CHECK(r.skippedSnapshots > 0); // no ack, no baseline, and a full set every resend timeout (R19)
    CHECK(r.deferredEvents == link.deferredEvents);
    CHECK(r.oversizeFallbacks == link.oversizeFallbacks);
    CHECK(r.clientsSynced == 0);
    CHECK(detail.clients[0].stats.stalls >= 1);
    CHECK(r.stalls == detail.clients[0].stats.stalls);
    CHECK_FALSE(r.budgetsOk());
}

} // TEST_SUITE("net/harness")
