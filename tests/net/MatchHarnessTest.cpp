// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The loopback match harness (Task 22a): whole matches in virtual time with the real server and the real clients, what
// the harness measures of them, the gates of budgetsOk(), the JSON, and the command line of `kartrush --sim-match`. The
// wall-clock mode runs only through the real-time files (and the CLI's --realtime), which these virtual cases do not
// touch. The audit's own rules, on synthetic logs, are MatchAuditTest.cpp.
#include "net/tools/MatchHarness.hpp"

#include "bots/BotFactory.hpp"
#include "core/Vec3.hpp"
#include "net/server/EventOutbox.hpp"
#include "net/tools/MatchAudit.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/tools/BotHook.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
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

struct StandardRun {
    MatchRunReport report;
    MatchRunDetail detail;
};

// The two-client match most cases look at, run once: a run takes seconds under the sanitizers.
const StandardRun& standardRun()
{
    static const StandardRun run = [] {
        StandardRun r;
        r.report = runLoopbackMatch(twoClients(), &r.detail);
        return r;
    }();
    return run;
}

// The keys of toJson()'s object, in order: it writes one key per line, so each line that starts with a quote has one.
std::vector<std::string> jsonKeys(const std::string& json)
{
    std::vector<std::string> keys;
    size_t pos = 0;
    while (pos < json.size()) {
        size_t end = json.find('\n', pos);
        if (end == std::string::npos) {
            end = json.size();
        }
        const std::string_view line = std::string_view(json).substr(pos, end - pos);
        const size_t first = line.find_first_not_of(' ');
        if (first != std::string_view::npos && line[first] == '"') {
            const size_t close = line.find('"', first + 1);
            keys.emplace_back(line.substr(first + 1, close - first - 1));
        }
        pos = end + 1;
    }
    return keys;
}

// The text after `"key": ` up to the comma or the line's end.
std::string jsonValue(const std::string& json, const std::string& key)
{
    const std::string needle = "\"" + key + "\": ";
    const size_t at = json.find(needle);
    REQUIRE(at != std::string::npos);
    const size_t start = at + needle.size();
    const size_t end = json.find_first_of(",\n", start);
    return json.substr(start, end - start);
}

std::vector<std::string> splitKeys(std::string_view text)
{
    std::vector<std::string> keys;
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find(' ', at), text.size());
        keys.emplace_back(text.substr(at, end - at));
        at = end + 1;
    }
    return keys;
}

// toJson()'s keys in the order the plan lists them (m10), split on spaces. Re-pinned by M6 Task 16: "arena" leads,
// so that a soak on another arena cannot pass on Proving Grounds (review I4).
std::vector<std::string> expectedKeys()
{
    constexpr std::string_view kKeys =
        "arena server_ticks clients_synced resyncs stalls corrections spurious_corrections excluded_windows "
        "bot_guesses correction_p95_m visible_jumps_per_10s replay_ticks_p95 down_kbps_peak up_kbps_peak "
        "events_agree event_overflow events_dropped oversize_packets oversize_fallbacks deferred_events "
        "skipped_snapshots pending_events_high_water owner_thread_violations budgets_ok provisional_targets_met";
    return splitKeys(kKeys);
}

// A report that passes every gate, with a client count, for the gate table to break one field of.
MatchRunReport goodReport()
{
    MatchRunReport r;
    r.serverTicks = 600;
    r.clients = 2;
    r.clientsSynced = 2;
    r.eventsAgree = true;
    r.downKbpsPeak = 200;
    r.upKbpsPeak = 30;
    r.replayTicksP95 = 13;
    r.pendingEventsHighWater = 60;
    return r;
}

// M5 (D17): a combat report of an ENet run that passes netemBudgetsOk() with every new figure at its limit.
MatchRunReport goodNetemReport()
{
    MatchRunReport r = goodReport();
    r.network = Network::Enet;
    r.combat = true;
    r.standingsAgree = true;
    r.combatTally = {10, kMinServerWrecksGate, 0, 5};
    r.visibleJumpsPer10s = 1.0f;
    r.shownWrecks = 100;
    r.cancelledWrecks = 1; // 1%
    r.wreckShowDelayP95Ticks = kWreckShowDelayP95GateTicks;
    r.snapshotDelivery = kSnapshotDeliveryGate;
    r.relayLossRate = 0.02;
    return r;
}

} // namespace
} // namespace kr::test

using namespace kr::test;

TEST_SUITE("net/harness") {
TEST_CASE("two clients play at 150 +- 20 ms with 2% loss: the match completes, and its report is full of real figures")
{
    const MatchRunReport& r = standardRun().report;
    const MatchRunDetail& detail = standardRun().detail;

    // The tick clock starts when both are seated, about 150 ms in, and runs for the rest of the seconds.
    CHECK(r.serverTicks >= static_cast<Tick>((kRunSeconds - 0.5) * 60));
    CHECK(r.serverTicks <= static_cast<Tick>(kRunSeconds * 60));
    CHECK(r.clients == 2);
    CHECK(r.clientsSynced == 2);
    CHECK(r.silentLinkDirections == 0);
    CHECK(r.budgetsOk());
    CHECK(r.resyncs == 0);
    CHECK(r.spuriousCorrections == 0);
    CHECK(r.eventsAgree);
    CHECK(r.oversizePackets == 0);
    CHECK(r.ownerThreadViolations == 0);
    CHECK(r.eventOverflow == 0);
    CHECK(r.eventsDropped == 0);
    // Not vacuous: bandwidth was measured, and the players were corrected now and then.
    CHECK(r.downKbpsPeak > 10);
    CHECK(r.upKbpsPeak > 5);
    CHECK(r.corrections > 0);
    CHECK(r.replayTicksP95 > 0);
    CHECK(r.correctionMaxMs > 0.0); // M7 Task 4: the pumps that replayed were timed

    // Both seats were played: occupied, driven, and away from their own spawns. A kart that was never driven, or was
    // placed on the wrong spawn, fails one of these (a raw distance check alone passes both).
    REQUIRE(detail.serverFinal.has_value());
    REQUIRE(detail.clients.size() == 2);
    const kr::sim::ArenaDef arena = kr::sim::provingGrounds();
    for (const MatchClientDetail& c : detail.clients) {
        REQUIRE(c.seat < 2);
        const kr::sim::KartState& kart = detail.serverFinal->karts[c.seat];
        CHECK(kart.active == 1);
        const kr::core::Vec3 spawn = arena.spawns[c.seat].ground;
        const float dx = kart.position.x - spawn.x;
        const float dz = kart.position.z - spawn.z;
        CHECK(dx * dx + dz * dz > 1.0f);
        const float speed = std::sqrt(kart.velocity.x * kart.velocity.x + kart.velocity.z * kart.velocity.z);
        CHECK(speed > 0.1f);
        CHECK(c.synced);
        CHECK(c.stats.snapshotsApplied > 30);
    }
    CHECK(detail.clients[0].seat != detail.clients[1].seat);
}

TEST_CASE(
    "the link conditions are applied: each client's smoothed RTT is the profile's 150 ms, give or take its jitter")
{
    const MatchRunDetail& detail = standardRun().detail;
    REQUIRE(detail.clients.size() == 2);
    for (const MatchClientDetail& c : detail.clients) {
        CHECK(c.stats.srttUs > 120'000);
        CHECK(c.stats.srttUs < 200'000);
        // 2% loss each way: over a few hundred packets, some were lost on each client's down link.
        CHECK(c.downPackets > 100);
    }
}

TEST_CASE("toJson emits exactly the listed snake_case keys, in order, with the report's own values")
{
    const MatchRunReport& r = standardRun().report;
    const std::string json = r.toJson();
    CHECK(jsonKeys(json) == expectedKeys());
    REQUIRE(json.size() > 2);
    CHECK(json.front() == '{');
    CHECK(json.find_last_not_of("\n ") == json.rfind('}'));
    CHECK(jsonValue(json, "server_ticks") == std::to_string(r.serverTicks));
    CHECK(jsonValue(json, "clients_synced") == "2");
    CHECK(jsonValue(json, "budgets_ok") == (r.budgetsOk() ? "true" : "false"));
    CHECK(jsonValue(json, "events_agree") == (r.eventsAgree ? "true" : "false"));
    CHECK(jsonValue(json, "provisional_targets_met") == (r.provisionalTargetsMet() ? "true" : "false"));
}

TEST_CASE("toJson prints a hand-made report: every field in its key, doubles in fixed notation, bools as words")
{
    MatchRunReport r;
    r.serverTicks = 10800;
    r.clientsSynced = 8;
    r.resyncs = 1;
    r.stalls = 2;
    r.corrections = 3;
    r.spuriousCorrections = 4;
    r.excludedWindows = 5;
    r.botGuesses = 6;
    r.correctionP95Meters = 0.25f;
    r.visibleJumpsPer10s = 0.5f;
    r.replayTicksP95 = 13;
    r.downKbpsPeak = 187.5;
    r.upKbpsPeak = 31.25;
    r.eventsAgree = true;
    r.eventOverflow = 7;
    r.eventsDropped = 8;
    r.oversizePackets = 9;
    r.oversizeFallbacks = 10;
    r.deferredEvents = 11;
    r.skippedSnapshots = 12;
    r.pendingEventsHighWater = 13;
    r.ownerThreadViolations = 14;
    const std::string json = r.toJson();
    const std::vector<std::pair<const char*, const char*>> expected{
        {"server_ticks", "10800"},
        {"clients_synced", "8"},
        {"resyncs", "1"},
        {"stalls", "2"},
        {"corrections", "3"},
        {"spurious_corrections", "4"},
        {"excluded_windows", "5"},
        {"bot_guesses", "6"},
        {"correction_p95_m", "0.2500"},
        {"visible_jumps_per_10s", "0.500"},
        {"replay_ticks_p95", "13.0"},
        {"down_kbps_peak", "187.500"},
        {"up_kbps_peak", "31.250"},
        {"events_agree", "true"},
        {"event_overflow", "7"},
        {"events_dropped", "8"},
        {"oversize_packets", "9"},
        {"oversize_fallbacks", "10"},
        {"deferred_events", "11"},
        {"skipped_snapshots", "12"},
        {"pending_events_high_water", "13"},
        {"owner_thread_violations", "14"},
        {"budgets_ok", "false"}, // a resync, spurious corrections and dropped events fail it
        {"provisional_targets_met", "true"}};
    for (const auto& [key, value] : expected) {
        INFO(key);
        CHECK(jsonValue(json, key) == value);
    }
    r.downKbpsPeak = std::nan(""); // never a number in a run, and never invalid JSON
    CHECK(jsonValue(r.toJson(), "down_kbps_peak") == "null");
}

TEST_CASE("two runs with one seed give identical reports, and another seed gives another")
{
    const MatchRunReport& a = standardRun().report;
    const MatchRunReport b = runLoopbackMatch(twoClients());
    CHECK(a.toJson() == b.toJson());
    CHECK(a.clientsSynced == 2);

    MatchRunOptions other = twoClients();
    other.seed = 2;
    const MatchRunReport c = runLoopbackMatch(other);
    CHECK(c.clientsSynced == 2);
    CHECK(c.toJson() != a.toJson());
}

TEST_CASE("every client's links have their own seeds: seed x 1000 + 2i up and + 2i + 1 down, all different")
{
    const MatchRunDetail& detail = standardRun().detail;
    REQUIRE(detail.clients.size() == 2);
    std::set<uint64_t> seeds;
    for (size_t i = 0; i < 2; ++i) {
        CHECK(detail.clients[i].up.seed == 1000 + 2 * i);
        CHECK(detail.clients[i].down.seed == 1000 + 2 * i + 1);
        seeds.insert(detail.clients[i].up.seed);
        seeds.insert(detail.clients[i].down.seed);
        // The rest of the profile is the options': a seed is the only thing set per client.
        CHECK(detail.clients[i].up.latencyUs == 75'000);
        CHECK(detail.clients[i].up.jitterUs == 10'000);
        CHECK(detail.clients[i].up.lossPerMille == 20);
        CHECK(detail.clients[i].down.latencyUs == 75'000);
    }
    CHECK(seeds.size() == 4);
}

TEST_CASE("the server and every client are pumped once per millisecond of match time: seconds x 1,000 pumps each")
{
    const MatchRunDetail& detail = standardRun().detail;
    const auto expected = static_cast<uint64_t>(kRunSeconds * 1000); // 5,000, and 2,000 under the sanitizers
    CHECK(detail.serverPumps == expected);
    REQUIRE(detail.clients.size() == 2);
    for (const MatchClientDetail& c : detail.clients) {
        CHECK(c.pumps == expected);
    }
    // ... and a pump is a millisecond of the clock, not a count that the clock outran.
    CHECK(kVirtualPumpStepUs == 1000);
    CHECK(detail.elapsedUs == static_cast<int64_t>(expected) * 1000);
}

TEST_CASE("every client's links carried packets in both directions, and the peaks are read from the right peer")
{
    const MatchRunReport& r = standardRun().report;
    const MatchRunDetail& detail = standardRun().detail;
    REQUIRE(detail.clients.size() == 2);
    double downMax = 0, upMax = 0;
    for (const MatchClientDetail& c : detail.clients) {
        // stats(0) and unknown peers are silent zeros: an off-by-one in the peer id would pass the gates on a peak of
        // 0.
        CHECK(c.upPackets > 100);
        CHECK(c.downPackets > 100);
        CHECK(c.upKbpsPeak > 5);
        CHECK(c.downKbpsPeak > 10);
        downMax = std::max(downMax, c.downKbpsPeak);
        upMax = std::max(upMax, c.upKbpsPeak);
    }
    CHECK(r.downKbpsPeak == downMax);
    CHECK(r.upKbpsPeak == upMax);
    // What the server counted for each link is found by the client's seat, whatever order the Hellos arrived in.
    for (const MatchClientDetail& c : detail.clients) {
        CHECK(c.serverSide.seat == c.seat);
        CHECK(c.serverSide.relays > 0);
        CHECK(c.serverSide.deltaSnapshots + c.serverSide.fullSnapshots > 0);
    }
    // The client sends one InputUp per predicted tick and the server one packet per tick: the uplink is the lighter.
    CHECK(r.upKbpsPeak < r.downKbpsPeak);
}

TEST_CASE("the report's server-side figures are the sums, and the maximum, of what the server counted per client")
{
    const MatchRunReport& r = standardRun().report;
    const MatchRunDetail& detail = standardRun().detail;
    REQUIRE(detail.clients.size() == 2);
    uint32_t fallbacks = 0, deferred = 0, skipped = 0, overflow = 0;
    size_t highWater = 0;
    for (const MatchClientDetail& c : detail.clients) {
        fallbacks += c.serverSide.oversizeFallbacks;
        deferred += c.serverSide.deferredEvents;
        skipped += c.serverSide.skippedSnapshots;
        overflow += c.serverSide.eventOverflow;
        highWater = std::max(highWater, c.serverSide.pendingEventsHighWater);
    }
    CHECK(r.oversizeFallbacks == fallbacks);
    CHECK(r.deferredEvents == deferred);
    CHECK(r.eventOverflow == overflow);
    // A clean link still skips a few snapshots before the first ack, and the outbox always holds some events: so these
    // two are not zero, and a report that left them out of the sum would say so.
    CHECK(r.skippedSnapshots == skipped);
    CHECK(skipped > 0);
    CHECK(r.pendingEventsHighWater == highWater);
    CHECK(highWater > 0);
    // The most is the largest client's, not the sum.
    CHECK(r.pendingEventsHighWater <= static_cast<size_t>(kOutboxHighWaterGate));
    CHECK(r.stalls == detail.clients[0].stats.stalls + detail.clients[1].stats.stalls);
}

TEST_CASE("events: the server's events reach every client's ledger, and the audit saw both sides")
{
    const MatchRunReport& r = standardRun().report;
    const MatchRunDetail& detail = standardRun().detail;
    CHECK(detail.serverEvents > 0);
    CHECK(detail.audit.serverEvents.size() == detail.serverEvents);
    CHECK(detail.audit.serverTicks.size() == r.serverTicks);
    REQUIRE(detail.clients.size() == 2);
    for (const MatchClientDetail& c : detail.clients) {
        CHECK(c.confirmedEvents > 0);
        CHECK(c.confirmedEvents <= detail.serverEvents);
    }
    CHECK(detail.audit.endTick == r.serverTicks);
    CHECK(detail.audit.serverDrivenSeats == 0);
}

TEST_CASE("the replays the harness counts are the replays the clients ran, and its percentiles are theirs")
{
    const MatchRunReport& r = standardRun().report;
    const MatchRunDetail& detail = standardRun().detail;
    uint32_t corrections = 0, resyncs = 0, mostJumps = 0;
    std::vector<float> lengths;
    std::vector<float> meters;
    for (const MatchClientDetail& c : detail.clients) {
        corrections += c.stats.corrections;
        resyncs += c.stats.resyncs;
        mostJumps = std::max(mostJumps, c.visibleJumps);
        // The lengths the tick log gave are the stepped ticks the client itself counted, replay by replay.
        uint32_t sum = 0;
        for (const uint32_t length : c.replayLengths) {
            sum += length;
            lengths.push_back(static_cast<float>(length));
        }
        CHECK(sum == c.stats.replayedTicks);
        CHECK(c.replayLengths.size() == c.stats.corrections + c.stats.resyncs);
        meters.insert(meters.end(), c.stats.localCorrectionMeters.begin(), c.stats.localCorrectionMeters.end());
    }
    CHECK(r.corrections == corrections);
    CHECK(r.resyncs == resyncs);
    REQUIRE_FALSE(lengths.empty());
    REQUIRE_FALSE(meters.empty());
    CHECK(r.replayTicksP95 == percentile95(lengths));
    CHECK(r.correctionP95Meters == percentile95(meters));
    CHECK(r.visibleJumpsPer10s == jumpsPer10s(mostJumps, r.serverTicks));
    // The replay of a correction is the round trip plus the lead: about 13 ticks at 150 ms.
    CHECK(r.replayTicksP95 >= 8);
    CHECK(r.replayTicksP95 <= kReplayTicksP95Gate);
    // One reconcile record per snapshot reconciled, and a tick logged per step.
    REQUIRE(detail.audit.clients.size() == 2);
    for (const AuditInput::Client& c : detail.audit.clients) {
        CHECK(c.reconciles.size() > 10);
        CHECK(c.ticks.size() > kRunSeconds * 40);
    }
}

TEST_CASE("a run that cannot be made, no seat or more than eight, fails the gates and says why")
{
    MatchRunOptions o;
    o.seconds = 1;
    SUBCASE("nobody")
    {
        o.clients = 0;
        o.serverSeats = 0;
    }
    SUBCASE("nine seats")
    {
        o.clients = 5;
        o.serverSeats = 4;
    }
    SUBCASE("a negative count")
    {
        o.clients = -1;
        o.serverSeats = 2;
    }
    SUBCASE("ENet in real time (M5 D17: the ENet mode pumps its server on this thread)")
    {
        o.clients = 1;
        o.network = Network::Enet;
        o.realtime = true;
    }
    SUBCASE("bot clients with no factory")
    {
        o.clients = 1;
        o.clientBots = kr::sim::BotLevel::Normal;
    }
    const MatchRunReport r = runLoopbackMatch(o);
    CHECK_FALSE(r.budgetsOk());
    CHECK(r.serverTicks == 0);
}

TEST_CASE("budgetsOk is every hard gate, at its boundary")
{
    CHECK(goodReport().budgetsOk());

    struct Breach {
        const char* what;
        void (*apply)(MatchRunReport&);
    };
    const std::vector<Breach> breaches{
        {"a client that never synced", [](MatchRunReport& r) { r.clientsSynced = 1; }},
        {"a resync", [](MatchRunReport& r) { r.resyncs = 1; }},
        {"a spurious correction", [](MatchRunReport& r) { r.spuriousCorrections = 1; }},
        {"events that disagree", [](MatchRunReport& r) { r.eventsAgree = false; }},
        {"the downlink just over 256 kbps", [](MatchRunReport& r) { r.downKbpsPeak = 256.001; }},
        {"the uplink just over 48 kbps", [](MatchRunReport& r) { r.upKbpsPeak = 48.001; }},
        {"a replay P95 of 20 ticks", [](MatchRunReport& r) { r.replayTicksP95 = 20; }},
        {"a packet over the limit", [](MatchRunReport& r) { r.oversizePackets = 1; }},
        {"a physics query off the owner's thread", [](MatchRunReport& r) { r.ownerThreadViolations = 1; }},
        {"an outbox that overflowed", [](MatchRunReport& r) { r.eventOverflow = 1; }},
        {"events the step dropped", [](MatchRunReport& r) { r.eventsDropped = 1; }},
        {"pending events one above the outbox gate",
         [](MatchRunReport& r) { r.pendingEventsHighWater = static_cast<size_t>(kOutboxHighWaterGate) + 1; }},
        // Its zero peak would pass the bandwidth gates vacuously.
        {"a link that carried nothing", [](MatchRunReport& r) { r.silentLinkDirections = 1; }},
        {"a NaN peak", [](MatchRunReport& r) { r.downKbpsPeak = std::nan(""); }},
    };
    for (const Breach& breach : breaches) {
        MatchRunReport r = goodReport();
        breach.apply(r);
        INFO(breach.what);
        CHECK_FALSE(r.budgetsOk());
    }

    // The limits themselves pass.
    MatchRunReport edge = goodReport();
    edge.downKbpsPeak = 256.0;
    edge.upKbpsPeak = 48.0;
    edge.replayTicksP95 = 19.0f;
    edge.pendingEventsHighWater = static_cast<size_t>(kOutboxHighWaterGate);
    CHECK(edge.budgetsOk());
}

TEST_CASE("weaponsOk (M6 Task 16, review B4): all 8 kinds used; 7 fail it, and budgetsOk() never looks at it")
{
    MatchRunReport r = goodNetemReport(); // a combat report that passes budgetsOk()
    REQUIRE(r.budgetsOk());
    r.weaponsUsed = 7;
    CHECK_FALSE(r.weaponsOk());
    CHECK(r.budgetsOk()); // M3's rules can never use 8: the old combat gates stand as they were
    CHECK(jsonValue(r.toJson(), "weapons_used") == "7");
    CHECK(jsonValue(r.toJson(), "weapons_ok") == "false");
    r.weaponsUsed = 8;
    CHECK(r.weaponsOk());
    CHECK(r.budgetsOk());
    CHECK(jsonValue(r.toJson(), "weapons_ok") == "true");
    r.weaponsUsed = 0;
    CHECK(r.budgetsOk());
}

TEST_CASE("the provisional targets are reported, never gated: P95 under 0.5 m and at most one visible jump per 10 s")
{
    MatchRunReport r = goodReport();
    r.correctionP95Meters = 0.499f;
    r.visibleJumpsPer10s = 1.0f;
    CHECK(r.provisionalTargetsMet());
    r.correctionP95Meters = 0.5f;
    CHECK_FALSE(r.provisionalTargetsMet());
    CHECK(r.budgetsOk()); // ... and a miss is not a failure
    r.correctionP95Meters = 0.1f;
    r.visibleJumpsPer10s = 1.01f;
    CHECK_FALSE(r.provisionalTargetsMet());
    CHECK(r.budgetsOk());
}

TEST_CASE("--sim-match: the flags set the run, and the profile's numbers are each way's half")
{
    std::string error;
    SUBCASE("the defaults")
    {
        const std::vector<std::string_view> args{};
        const auto o = parseSimMatchArgs(args, error);
        REQUIRE(o.has_value());
        CHECK(o->seconds == 180);
        CHECK(o->clients == 8);
        CHECK(o->serverSeats == 0);
        CHECK_FALSE(o->realtime);
        CHECK(o->firePressEveryTicks == 120);
        CHECK(o->seed == 1);
        CHECK(o->up.latencyUs == 75'000);
        CHECK(o->up.jitterUs == 10'000);
        CHECK(o->up.lossPerMille == 20);
        CHECK(o->down.latencyUs == 75'000);
        CHECK(o->down.jitterUs == 10'000);
        CHECK(o->down.lossPerMille == 20);
        CHECK(o->arenaId == 0); // Proving Grounds
    }
    SUBCASE("--arena names the arena by ArenaIds' names (M6 Task 16)")
    {
        const std::vector<std::string_view> lava{"--arena", "lava-isle"};
        CHECK(parseSimMatchArgs(lava, error)->arenaId == 1);
        const std::vector<std::string_view> sky{"--arena=sky-docks"};
        CHECK(parseSimMatchArgs(sky, error)->arenaId == 2);
        const std::vector<std::string_view> proving{"--arena", "proving-grounds"};
        CHECK(parseSimMatchArgs(proving, error)->arenaId == 0);
    }
    SUBCASE("--bots leaves the rest of the eight to clients")
    {
        const std::vector<std::string_view> args{"--bots", "3"};
        const auto o = parseSimMatchArgs(args, error);
        REQUIRE(o.has_value());
        CHECK(o->serverSeats == 3);
        CHECK(o->clients == 5);
    }
    SUBCASE("spec section 6's soak: --bots 8")
    {
        const std::vector<std::string_view> args{"--bots", "8", "--seconds", "180"};
        const auto o = parseSimMatchArgs(args, error);
        REQUIRE(o.has_value());
        CHECK(o->serverSeats == 8);
        CHECK(o->clients == 0);
    }
    SUBCASE("every flag, in both forms")
    {
        const std::vector<std::string_view> args{
            "--seconds=2.5", "--bots",       "1",  "--clients=2", "--rtt-ms", "250", "--jitter-ms=0", "--loss-pct",
            "0.5",           "--fire-every", "15", "--realtime",  "--seed",   "42"};
        const auto o = parseSimMatchArgs(args, error);
        REQUIRE(o.has_value());
        CHECK(o->seconds == 2.5);
        CHECK(o->serverSeats == 1);
        CHECK(o->clients == 2);
        CHECK(o->up.latencyUs == 125'000);
        CHECK(o->down.latencyUs == 125'000);
        CHECK(o->up.jitterUs == 0);
        CHECK(o->up.lossPerMille == 5);
        CHECK(o->down.lossPerMille == 5);
        CHECK(o->firePressEveryTicks == 15);
        CHECK(o->realtime);
        CHECK(o->seed == 42);
    }
    SUBCASE("--fire-every 0 never fires")
    {
        const std::vector<std::string_view> args{"--fire-every", "0"};
        const auto o = parseSimMatchArgs(args, error);
        REQUIRE(o.has_value());
        CHECK(o->firePressEveryTicks == 0);
    }
    CHECK(error.empty());
}

TEST_CASE("--sim-match: a bad flag or value is a usage error with a message")
{
    const std::vector<std::vector<std::string_view>> bad{
        {"--lag", "3"},                    // an unknown flag
        {"--seconds"},                     // a flag without its value
        {"--seconds", "soon"},             // not a number
        {"--bots", "2x"},                  // trailing characters
        {"--seconds", "nan"},              // numbers that are not
        {"--seconds", "1e3"},              //
        {"--bots", "4", "--clients", "5"}, // more than eight seats
        {"--bots", "9"},                   // bots alone over eight
        {"--clients", "0"},                // no seat at all
        {"--loss-pct", "101"},             // more than all of them
        {"--rtt-ms", "-5"},                // a negative time
        {"--rtt-ms", "5000"},              // a longer one than the links take
        {"--fire-every", "1"},             // a cadence no input history has
        {"--fire-every", "70000"},         // one that does not fit
        {"--seconds", "0"},                // a run of no seconds
        {"--realtime=1"},                  // a switch with a value
        {"--arena", "moon"},               // an arena that does not exist (M6 Task 16)
        {"--arena", "lava_isle"},          // ArenaIds' names only
        {"--arena"},                       //
    };
    for (const std::vector<std::string_view>& args : bad) {
        std::string error;
        INFO(args.front());
        CHECK_FALSE(parseSimMatchArgs(args, error).has_value());
        CHECK_FALSE(error.empty());
    }
}

TEST_CASE("kartrush --sim-match --seconds 5 prints the JSON and exits 0")
{
    // Eight clients, as --clients defaults to 8 - bots: under the sanitizers two, which is what a 2 s run can afford.
#ifdef KR_SANITIZE
    const std::vector<std::string_view> args{"--seconds", "2", "--clients", "2"};
    const char* const synced = "2";
#else
    const std::vector<std::string_view> args{"--seconds", "5"};
    const char* const synced = "8";
#endif
    std::string text;
    const int code = runSimMatchTo(args, [&text](std::string_view piece) { text += piece; });
    CHECK(code == 0);
    CHECK(jsonKeys(text) == expectedKeys());
    CHECK(jsonValue(text, "budgets_ok") == "true");
    CHECK(jsonValue(text, "clients_synced") == synced);
    CHECK(jsonValue(text, "arena") == "\"proving-grounds\"");
    CHECK(text.back() == '\n');
}

TEST_CASE("kartrush --sim-match --help prints the usage and exits 0")
{
    std::string text;
    const std::vector<std::string_view> args{"--seconds", "7", "--help"};
    CHECK(runSimMatchTo(args, [&text](std::string_view piece) { text += piece; }) == 0);
    CHECK(text.find("--sim-match") != std::string::npos);
    CHECK(text.find("--fire-every") != std::string::npos);
}

TEST_CASE("kartrush --sim-match exits 1 when a gate fails, 2 for a usage error, and prints nothing for a usage error")
{
    {
        std::string text;
        const std::vector<std::string_view> args{"--bogus"};
        CHECK(runSimMatchTo(args, [&text](std::string_view piece) { text += piece; }) == 2);
        CHECK(text.empty());
    }
    {
        // A client that never gets a snapshot to sync from: every packet lost on the way down, and up.
        std::string text;
        const std::vector<std::string_view> args{"--seconds", "1", "--clients", "1", "--loss-pct", "100"};
        CHECK(runSimMatchTo(args, [&text](std::string_view piece) { text += piece; }) == 1);
        CHECK(jsonValue(text, "budgets_ok") == "false");
        CHECK(jsonValue(text, "clients_synced") == "0");
    }
}

TEST_CASE("the peak meter is the worst 1 s window of the cumulative wire bytes: not an average, not a longer window")
{
    // 100 kbit/s, 12,500 B a second, sampled every 10 ms: 125 B each.
    const auto steady = [](PeakMeter& m, int64_t fromUs, int64_t toUs, uint64_t& total) {
        for (int64_t t = fromUs; t < toUs; t += 10'000) {
            total += 125;
            m.sample(t + 10'000, total);
        }
    };
    {
        PeakMeter m;
        uint64_t total = 0;
        m.sample(0, 0);
        steady(m, 0, 5'000'000, total);
        CHECK(m.peakKbps() == doctest::Approx(100.0).epsilon(0.01));
    }
    {
        // A burst of 10,000 B in 10 ms (80 kbit/s over a second) on top of the steady 100: the worst second has both.
        PeakMeter m;
        uint64_t total = 0;
        m.sample(0, 0);
        steady(m, 0, 5'000'000, total);
        total += 10'000;
        m.sample(5'010'000, total);
        steady(m, 5'010'000, 9'000'000, total);
        CHECK(m.peakKbps() == doctest::Approx(180.0).epsilon(0.01)); // a 5 s window would say 116
    }
    {
        // Two bursts of 2,000 B 1.2 s apart are never in one second: 16 kbit/s, not 32.
        PeakMeter m;
        m.sample(0, 0);
        m.sample(1'000'000, 0);
        m.sample(1'010'000, 2'000);
        m.sample(2'200'000, 2'000);
        m.sample(2'210'000, 4'000);
        m.sample(3'500'000, 4'000);
        CHECK(m.peakKbps() == doctest::Approx(16.0).epsilon(0.01));
    }
    {
        // Less than a second of samples: everything counts, as one second's.
        PeakMeter m;
        m.sample(0, 0);
        m.sample(200'000, 5'000);
        m.sample(400'000, 5'000);
        CHECK(m.peakKbps() == doctest::Approx(40.0));
    }
    CHECK(PeakMeter{}.peakKbps() == 0.0);
}

TEST_CASE("the report's figures: nearest-rank percentile, jumps per 10 s of match, and ADR-004's fire cadence")
{
    CHECK(kGatedFireCadenceTicks == 15); // one projectile per 15 ticks per seat
    CHECK(percentile95({}) == 0.0f);
    CHECK(percentile95({7.0f}) == 7.0f);
    std::vector<float> twenty, twentyOne;
    for (int i = 20; i >= 1; --i) { // out of order on purpose
        twenty.push_back(static_cast<float>(i));
    }
    CHECK(percentile95(twenty) == 19.0f); // ceil(0.95 x 20) = 19th
    twentyOne = twenty;
    twentyOne.push_back(21.0f);
    CHECK(percentile95(twentyOne) == 20.0f); // ceil(0.95 x 21) = 20th
    std::vector<float> hundred;
    for (int i = 1; i <= 100; ++i) {
        hundred.push_back(static_cast<float>(i));
    }
    CHECK(percentile95(hundred) == 95.0f);
    // A tail that is more than 5% of the sample is seen: three of twenty large ones.
    std::vector<float> tail(17, 1.0f);
    tail.insert(tail.end(), {50.0f, 60.0f, 70.0f});
    CHECK(percentile95(tail) == 60.0f);

    CHECK(jumpsPer10s(0, 600) == 0.0f);
    CHECK(jumpsPer10s(1, 600) == 1.0f); // one in 10 s
    CHECK(jumpsPer10s(2, 600) == 2.0f);
    CHECK(jumpsPer10s(3, 1800) == 1.0f); // three in 30 s
    CHECK(jumpsPer10s(1, 10800) == doctest::Approx(1.0 / 18.0));
    CHECK(jumpsPer10s(5, 0) == 0.0f); // no match, no rate
}

TEST_CASE("netemBudgetsOk (D17): budgetsOk and the gate's four more checks, each at its boundary, and a lossy relay")
{
    CHECK(goodNetemReport().budgetsOk());
    CHECK(goodNetemReport().netemBudgetsOk());
    CHECK(kShownFalseWreckGate == 0.01);
    CHECK(kMinServerWrecksGate == 10);
    CHECK(kWreckShowDelayP95GateTicks == 30.0f);
    CHECK(kSnapshotDeliveryGate == 0.95);

    struct Breach {
        const char* what;
        void (*apply)(MatchRunReport&);
    };
    const std::vector<Breach> breaches{
        {"shown false wrecks at 2%", [](MatchRunReport& r) { r.cancelledWrecks = 2; }},
        {"9 server wrecks", [](MatchRunReport& r) { r.combatTally.deaths = 9; }},
        {"a show delay p95 of 31 ticks", [](MatchRunReport& r) { r.wreckShowDelayP95Ticks = 31.0f; }},
        {"snapshot delivery 0.94", [](MatchRunReport& r) { r.snapshotDelivery = 0.94; }},
        {"1.1 visible jumps per 10 s", [](MatchRunReport& r) { r.visibleJumpsPer10s = 1.1f; }},
        {"a relay that lost nothing on a lossy profile", [](MatchRunReport& r) { r.relayLossRate = 0.0; }},
        {"a budgetsOk() failure (a resync)", [](MatchRunReport& r) { r.resyncs = 1; }},
        {"a NaN delay", [](MatchRunReport& r) { r.wreckShowDelayP95Ticks = std::nanf(""); }},
        {"a NaN delivery", [](MatchRunReport& r) { r.snapshotDelivery = std::nan(""); }},
        {"one judged server wreck one client never showed (review M11)",
         [](MatchRunReport& r) { r.unshownWrecks = 1; }},
    };
    for (const Breach& breach : breaches) {
        MatchRunReport r = goodNetemReport();
        breach.apply(r);
        INFO(breach.what);
        CHECK_FALSE(r.netemBudgetsOk());
    }
}

TEST_CASE("review M11: a client's unshown wrecks are the judged server wrecks it never played, whole event by whole "
          "event")
{
    using kr::sim::EventKind;
    using kr::sim::SimEvent;
    const SimEvent a{10, EventKind::KartWrecked, 1, 2, 0, 0};
    const SimEvent b{20, EventKind::KartWrecked, 3, kr::sim::kNoSeat, 0, 0};
    const SimEvent late{150, EventKind::KartWrecked, 4, 1, 0, 0}; // after the horizon: not judged
    const SimEvent loot{15, EventKind::LootPicked, 2, kr::sim::kNoSeat, 0, 7};
    const std::vector<SimEvent> server{b, a, loot, late, a}; // the server's log, a duplicate included
    CHECK(countUnshownWrecks(server, 100, {a, b}) == 0);
    CHECK(countUnshownWrecks(server, 100, {b, a, a}) == 0);
    CHECK(countUnshownWrecks(server, 100, {a}) == 1);                                           // this client missed b
    CHECK(countUnshownWrecks(server, 100, {a, {20, EventKind::KartWrecked, 3, 1, 0, 0}}) == 1); // b, credited
    CHECK(countUnshownWrecks(server, 100, {}) == 2);
    CHECK(countUnshownWrecks(server, 150, {a, b}) == 1); // the horizon is inclusive
}

TEST_CASE("a loopback run's JSON keeps exactly its old keys, in order; an ENet run adds D17's six after M4's, before "
          "budgets_ok")
{
    MatchRunReport r = goodNetemReport();
    r.network = Network::Loopback;
    r.botSeats = 2;
    // Re-pinned by M6 Task 16: "arena" leads (expectedKeys, review I4) and "weapons_ok" follows "weapons_used" (B4).
    const std::vector<std::string> m1 = expectedKeys();
    std::vector<std::string> loopback(m1.begin(), m1.end() - 2);
    for (const std::string& key : splitKeys(
             "kills deaths void_deaths pickups weapons_used weapons_ok standings_agree predicted_wrecks false_wrecks "
             "false_wreck_rate bot_seats bot_level bot_kills bot_kills_per_min bot_env_deaths bot_max_stuck_s "
             "bot_max_loiter_s bot_min_pickups bot_input_repeat")) {
        loopback.push_back(key);
    }
    std::vector<std::string> enet = loopback;
    loopback.insert(loopback.end(), m1.end() - 2, m1.end());
    CHECK(jsonKeys(r.toJson()) == loopback);
    CHECK(jsonValue(r.toJson(), "arena") == "\"proving-grounds\"");
    r.arenaId = 2;
    CHECK(jsonValue(r.toJson(), "arena") == "\"sky-docks\"");

    r.network = Network::Enet;
    r.shownWrecks = 120;
    r.tentativeWrecksDropped = 7;
    r.wreckShowDelayP95Ticks = 14;
    r.snapshotDelivery = 0.9812;
    r.relayLossRate = 0.0199;
    r.correctionMaxMs = 1.25;
    for (const std::string& key : splitKeys("network shown_wrecks tentative_wrecks_dropped wreck_show_delay_p95_ticks "
                                            "snapshot_delivery relay_loss_rate correction_max_ms")) {
        enet.push_back(key);
    }
    enet.insert(enet.end(), m1.end() - 2, m1.end());
    const std::string json = r.toJson();
    CHECK(jsonKeys(json) == enet);
    CHECK(jsonValue(json, "network") == "\"enet\"");
    CHECK(jsonValue(json, "shown_wrecks") == "120");
    CHECK(jsonValue(json, "tentative_wrecks_dropped") == "7");
    CHECK(jsonValue(json, "wreck_show_delay_p95_ticks") == "14.0");
    CHECK(jsonValue(json, "snapshot_delivery") == "0.9812");
    CHECK(jsonValue(json, "relay_loss_rate") == "0.0199");
    CHECK(jsonValue(json, "correction_max_ms") == "1.250");
}

TEST_CASE("bot clients (D17): one warm-up request, then each client's bot is made at its first input, for its seat "
          "with every seat in the mask; the shown wrecks, their delay and the snapshot delivery are measured")
{
    std::vector<kr::sim::BotRequest> requests;
    const kr::sim::BotFactory real = kr::bots::botFactory();
    MatchRunOptions o; // 150 +- 20 ms, 2% loss
    o.clients = 2;
    o.serverSeats = 6; // M1's scripted karts, firing at the gated cadence: wrecks to measure
    o.seconds = 12;
    o.firePressEveryTicks = kGatedFireCadenceTicks;
    o.rules.combat = true;
    o.rules.matchTicks = 9 * kr::sim::kTickHz;
    o.clientBots = kr::sim::BotLevel::Normal;
    o.bots = [&requests, &real](const kr::sim::BotRequest& request) {
        REQUIRE(request.arena != nullptr); // read during the call only
        requests.push_back(request);
        return real(request);
    };
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(o, &detail);
    INFO(r.toJson());

    REQUIRE(detail.clients.size() == 2);
    REQUIRE(requests.size() == 3);
    std::set<uint8_t> seats;
    for (const kr::sim::BotRequest& request : requests) {
        CHECK(request.botMask == 0xFF);
        CHECK(request.level == kr::sim::BotLevel::Normal);
        CHECK(request.matchSeed == o.seed);
        CHECK(request.rules.combat);
    }
    seats.insert(requests[1].seat);
    seats.insert(requests[2].seat);
    CHECK(seats == std::set<uint8_t>{detail.clients[0].seat, detail.clients[1].seat});

    // The bots drove: each client's kart left its spawn.
    REQUIRE(detail.serverFinal.has_value());
    const kr::sim::ArenaDef arena = kr::sim::provingGrounds();
    for (const MatchClientDetail& c : detail.clients) {
        REQUIRE(c.seat < kr::sim::kMaxKarts);
        const kr::core::Vec3 at = detail.serverFinal->karts[c.seat].position;
        const kr::core::Vec3 spawn = arena.spawns[c.seat].ground;
        CHECK((at.x - spawn.x) * (at.x - spawn.x) + (at.z - spawn.z) * (at.z - spawn.z) > 1.0f);
    }

    // Every server wreck old enough to be judged was shown on both clients; each was shown with a measured delay.
    std::vector<kr::sim::SimEvent> judged;
    for (const kr::sim::SimEvent& e : detail.audit.serverEvents) {
        if (int64_t{e.tick} <= int64_t{r.serverTicks} - int64_t{kEventAuditHorizonTicks}) {
            judged.push_back(e);
        }
    }
    const uint32_t serverWrecks = tallyCombat(judged).deaths;
    MESSAGE(serverWrecks << " server wrecks judged; shown " << r.shownWrecks << ", show delay p95 "
                         << r.wreckShowDelayP95Ticks << " ticks, delivery " << r.snapshotDelivery << ", "
                         << r.tentativeWrecksDropped << " tentative dropped, " << r.cancelledWrecks << " false");
    CHECK(r.eventsAgree);
    REQUIRE(serverWrecks >= 1);
    CHECK(r.shownWrecks >= 2 * serverWrecks);
    CHECK(r.unshownWrecks == 0); // review M11: the same, judged directly, wreck by wreck
    CHECK(r.wreckShowDelayP95Ticks > 0.0f);
    CHECK(r.wreckShowDelayP95Ticks <= kWreckShowDelayP95GateTicks);

    // Delivery is the worst client's snapshots applied over those the server sent it; the drops are summed.
    double worst = 1.0;
    uint32_t dropped = 0;
    for (const MatchClientDetail& c : detail.clients) {
        const uint32_t sent = c.serverSide.deltaSnapshots + c.serverSide.fullSnapshots;
        REQUIRE(sent > 0);
        worst = std::min(worst, static_cast<double>(c.stats.snapshotsApplied) / sent);
        dropped += c.stats.tentativeWrecksDropped;
    }
    CHECK(r.snapshotDelivery == worst);
    CHECK(r.snapshotDelivery > 0.9);
    CHECK(r.snapshotDelivery <= 1.0);
    CHECK(r.tentativeWrecksDropped == dropped);
    // No relay on the loopback, and none of D17's keys in its JSON.
    CHECK(r.relayLossRate == 0.0);
    CHECK(r.toJson().find("shown_wrecks") == std::string::npos);
}
} // TEST_SUITE("net/harness")
