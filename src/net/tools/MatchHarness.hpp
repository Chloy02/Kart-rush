// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The loopback match harness (Task 22a): a MatchServer and up to eight PredictedClients, each client on its own link of
// the loopback hub, driven by scripted drivers through a whole match, and what the match showed: the corrections and
// replays, the bandwidth of the worst second, the audits of MatchAudit.hpp. The M1 exit gates (Task 22b), `kartrush
// --sim-match` and the bots' local matches all run through it.
//
// M4 (D14, D15): with a bot level, its server seats are bots made by the BotFactory it is given (bots::botFactory()
// from main.cpp: nothing under src/net includes bots/), and the report adds the soak metrics of the bot seats.
//
// Two ways to run it, from one thread of the caller's:
//   virtual   a ManualClock, and this thread pumps the server and every client every kVirtualPumpStepUs: the match is
//             reproducible, and the same seed gives the same report to the last digit;
//   realtime  a MatchServerThread on a SteadyClock, and this thread pumps the clients every millisecond: how the game
//             runs, with the run's figures no longer reproducible.
// M5 (D17) adds a third, the netem gate's: real ENet sessions through impairment relays (Network::Enet).
#pragma once

#include "net/client/PredictedClient.hpp"
#include "net/server/MatchServer.hpp"
#include "net/tools/MatchAudit.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/tools/BotHook.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kr::net {

// ADR-004: one projectile per 15 ticks per seat, the cadence the sustained bandwidth gate (256 kbps) is stated at (M1).
// A faster fire is a stress run: its caps, event channel and packet limit are gated, and its bandwidth only reported.
inline constexpr uint16_t kGatedFireCadenceTicks = 15;
// Virtual mode pumps the server and every client every millisecond of match time (m11): the server catches up at most
// eight ticks per pump, and a client's RTT samples are suppressed when it goes 50 ms between two pumps.
inline constexpr int64_t kVirtualPumpStepUs = 1'000;

// M5 (D17): how the clients reach the server.
//   Loopback  the LoopbackHub, its links impaired as `up` and `down` say (virtual or real time);
//   Enet      a MatchServer on an EnetTransport on 127.0.0.1:0, pumped inline on this thread on a SteadyClock, so its
//             state stays readable for the audits and the standings; each client on an EnetTransport through its own
//             NetemRelay(up, down) (D16). The match lasts `seconds` from its first tick, as in real-time mode. Not with
//             `realtime`. The links' figures are the relays': real datagrams, + 28 B each (NetemRelay::wireBytes()),
//             and a packet over the limit is refused by EnetTransport::send(), so oversizePackets stays 0 there: it
//             would show as a snapshot not delivered, or a client not synced.
enum class Network : uint8_t { Loopback, Enet };

struct MatchRunOptions {
    int clients = 8, serverSeats = 0; // clients + serverSeats <= 8; server seats are seats 0 ... serverSeats - 1
    double seconds = 60;
    bool realtime = false; // MatchServerThread + SteadyClock; otherwise one thread on a ManualClock
    // 150 +- 20 ms RTT, 2% loss (ADR-005's netem profile); the seeds are set per client, below.
    LinkConditions up{75'000, 10'000, 20, 0}, down{75'000, 10'000, 20, 0};
    uint16_t firePressEveryTicks = 120;
    uint64_t seed = 1;
    // M3: the match's rules, on the server and on every client (D1, D3). With combat on, the standings are judged
    // kEventAuditHorizonTicks after the match's end, so matchTicks should end at least that long before the run does,
    // and the run is in virtual time only, where the server's world can be read.
    sim::MatchRules rules{};
    // M4: with a level, the server seats are bots, each made by `bots` (which must be set) before the match, with the
    // server seats as the bot mask; virtual time only, where the stuck runs are measured. None: M1's ScriptedDriver.
    std::optional<sim::BotLevel> botLevel;
    sim::BotFactory bots;
    Network network = Network::Loopback; // M5 (D17)
    // M5 (D17): with a level, each client's input comes from a bot made by `bots` (which must be set) at its first
    // input call, with its seat and a bot mask of 0xFF; the arena's graph is warmed by one request before the run.
    // None: M1's ScriptedDriver.
    std::optional<sim::BotLevel> clientBots;
    // M6 Task 16: the arena, by its id in ArenaIds (net/model/ArenaIds.hpp), on the server, every client and every bot
    // request. M1's scripted drivers know Proving Grounds' open site only, so another arena is for bots.
    uint8_t arenaId = 0;
};
// Client i's links, in connect order, use the seeds seed x 1000 + 2i (up) and seed x 1000 + 2i + 1 (down): two links
// with one seed lose the same packets (finding 24).

// The ceilings of budgetsOk() (the plan's shared numbers, ADR-004 as revised on 2026-11-04). Per client, in the worst 1
// s window, in wire bytes.
inline constexpr double kDownKbpsGate = 256.0, kUpKbpsGate = 48.0;
// The replay of a correction at 250 ms is 18 ticks, so 19 leaves one tick of margin.
inline constexpr float kReplayTicksP95Gate = 19.0f;

// D15's soak budgets, per run of a match with bot seats (botBudgetsOk). A stuck run is the consecutive Driving,
// match-not-over ticks a seat spends within kBotStuckRadiusM (on the ground plane) of where the run started; it
// restarts where the kart leaves that disc (review I5: progress, not speed). The longest of any bot seat is gated.
inline constexpr double kBotStuckGateSeconds = 5.0;
inline constexpr float kBotStuckRadiusM = 5.0f;
// Task 6 (wave-A review I1; coordinator ruling R-M4-1, a stricter D15 budget): the loiter run, the same rule within a
// 12 m disc, catches a kart circling one spot, which leaves the 5 m disc on every lap. Gated at 15 s.
inline constexpr double kBotLoiterGateSeconds = 15.0;
inline constexpr float kBotLoiterRadiusM = 12.0f;
inline constexpr uint32_t kBotEnvDeathsGate = 1; // the bot seats' uncredited Void wrecks, summed
// With combat: the bot seats' kills per minute of match, and the fewest pickups of any bot seat.
inline constexpr double kBotKillsPerMinuteGate = 2.5;
inline constexpr uint32_t kBotPickupsGate = 1;

// M5's netem gate (D14, D17), the checks netemBudgetsOk() adds to budgetsOk(): shown false wrecks (a KartWrecked
// played, then cancelled) at most 1% of the shown wrecks, with at least 10 server wrecks; the show delay's p95 at most
// 30 ticks; the worst client's snapshot delivery at least 0.95, so an ENet throttle that drops snapshots fails; and
// every judged server wreck shown on every client (review M11: unshownWrecks 0).
inline constexpr double kShownFalseWreckGate = 0.01;
inline constexpr uint32_t kMinServerWrecksGate = 10;
inline constexpr float kWreckShowDelayP95GateTicks = 30.0f;
inline constexpr double kSnapshotDeliveryGate = 0.95;

struct MatchRunReport {
    sim::Tick serverTicks = 0;
    uint32_t clientsSynced = 0, resyncs = 0, stalls = 0, corrections = 0;
    uint32_t spuriousCorrections = 0, excludedWindows = 0, botGuesses = 0;
    // The own kart's raw move per correction, pooled over the clients (95th percentile, nearest rank); and the worst
    // client's jumps of more than 0.5 m after smoothing, per 10 s of match; and the replay length of every replay
    // (corrections and resyncs), pooled the same way.
    float correctionP95Meters = 0, visibleJumpsPer10s = 0, replayTicksP95 = 0;
    // The worst 1 s window of any client, in wire bytes (payload + 40 B per packet).
    double downKbpsPeak = 0, upKbpsPeak = 0;
    bool eventsAgree = false;
    uint32_t eventOverflow = 0, eventsDropped = 0, oversizePackets = 0;
    uint32_t oversizeFallbacks = 0, deferredEvents = 0, skippedSnapshots = 0; // summed over clients (M1, m3)
    size_t pendingEventsHighWater = 0;
    uint64_t ownerThreadViolations = 0; // the server's and every client's

    // M3, with rules.combat on (toJson then writes their keys before budgets_ok): the server's events tallied; the
    // kinds of weapon its world showed in use; whether every client's confirmed and predicted match blocks give the
    // server's standings once the match is kEventAuditHorizonTicks over (matchBlocksAgree), which budgetsOk() then
    // needs; and the clients' wrecks, predicted and cancelled (false wrecks: reported, never gated), summed.
    bool combat = false, standingsAgree = false;
    CombatTally combatTally;
    uint32_t weaponsUsed = 0, predictedWrecks = 0, cancelledWrecks = 0;
    // M6 Task 16 (review I4): the run's arena, its id in ArenaIds; toJson writes its name first, as "arena".
    uint8_t arenaId = 0;

    // M4, with bot seats (toJson then writes their keys after M3's and before budgets_ok): how many, at what level, and
    // D15's figures over them. Kills: the KartWrecked events credited to a bot seat, and per minute of match (the
    // ticks run, at most matchTicks with combat). Environment deaths: a bot seat's Void wreck credited to nobody. The
    // longest stuck run of any bot seat, in seconds. The fewest pickups of any bot seat. The share of a bot seat's
    // applied inputs that equal its previous tick's (D9's repeat).
    uint32_t botSeats = 0;
    sim::BotLevel botLevel = sim::BotLevel::Normal;
    uint32_t botKills = 0, botEnvDeaths = 0, botMinPickups = 0;
    double botKillsPerMinute = 0, botMaxStuckSeconds = 0, botInputRepeat = 0;
    double botMaxLoiterSeconds = 0; // the longest loiter run of any bot seat, s (kBotLoiterRadiusM)

    // M5 (D17), measured in every run, written by toJson only for an ENet one (after M4's keys, before budgets_ok), so
    // a loopback run's JSON is unchanged. Shown wrecks: the clients' KartWrecked Plays, summed; cancelledWrecks are the
    // shown ones taken back. Tentative wrecks dropped: never shown (D14), summed. The show delay of a Play is
    // predictedTick() - the wreck's tick at the pump that played it; its p95 is over every Play of every client.
    // Snapshot delivery: the worst client's snapshotsApplied over the snapshots the server sent it (deltas and full
    // sets). Relay loss: what the relays lost over what they carried, both ways, every client; 0 on the loopback.
    Network network = Network::Loopback;
    uint32_t shownWrecks = 0, tentativeWrecksDropped = 0;
    // Review M11, also not in the JSON: the server's wrecks judged by the audit (up to kEventAuditHorizonTicks before
    // the end) that a client never played, summed over the clients (countUnshownWrecks).
    uint32_t unshownWrecks = 0;
    float wreckShowDelayP95Ticks = 0;
    double snapshotDelivery = 0, relayLossRate = 0;
    // M7 Task 4 (spec 9.2, ADR-004's 3 ms): the worst correction's cost, the longest wall-clock time of any client's
    // pump that ran a replay (a correction or a resync), in ms. The pump's other work counts too, so it is a ceiling.
    // Measured in every run and written, as "correction_max_ms", for an ENet run only, so that a loopback run's JSON
    // stays reproducible; reported, never gated.
    double correctionMaxMs = 0;

    // The run's own bookkeeping, beyond the JSON: the number of clients, so that "every client synced" has a count to
    // meet, and the client-direction pairs whose link carried no packet, which a mis-mapped peer id gives and which
    // would otherwise pass the bandwidth gate with a peak of zero. Both are 0 in a report built by hand, which passes.
    uint32_t clients = 0, silentLinkDirections = 0;

    // The hard gates: every client synced; no resync, no spurious correction; the events agree; the worst second's
    // bandwidth within kDownKbpsGate and kUpKbpsGate; the replay P95 within kReplayTicksP95Gate; no packet over the
    // limit; no off-thread physics query; no event lost (outbox overflow, the step's buffer, a client's buffer); and
    // the outbox's pending high water within kOutboxHighWaterGate; with combat, the standings agree and the server saw
    // at least one wreck and one pickup (standings agree trivially when nobody scores: review M2); with bot seats,
    // botBudgetsOk(). Drives --sim-match's exit code.
    [[nodiscard]] bool budgetsOk() const;
    // D15: the longest stuck run within kBotStuckGateSeconds, the longest loiter run within kBotLoiterGateSeconds
    // (Task 6) and the environment deaths within kBotEnvDeathsGate; with
    // combat, the kills per minute at least kBotKillsPerMinuteGate and every bot seat at least kBotPickupsGate pickups.
    [[nodiscard]] bool botBudgetsOk() const;
    // M6 Task 16 (spec 9.4, review B4): every weapon of v1 used, weaponsUsed == 8. Never part of budgetsOk(), as M3's
    // rules can use only 4; the v1 soak lines of check-all.sh require its "weapons_ok" in the JSON.
    [[nodiscard]] bool weaponsOk() const;
    // M5's netem gate (D17): budgetsOk(); at most one visible correction per 10 s (gated from M5 on, spec 9.3); the
    // checks of kShownFalseWreckGate's comment; and a relay that lost some datagrams (it really impaired), as the
    // gate's profile is a lossy one.
    [[nodiscard]] bool netemBudgetsOk() const;
    // correctionP95Meters < 0.5 and visibleJumpsPer10s <= 1: reported, never gated (finding 23).
    [[nodiscard]] bool provisionalTargetsMet() const;
    // snake_case keys, in this order (m10): one object, one key per line.
    [[nodiscard]] std::string toJson() const;
};

// What one client of a run saw, for the tests that prove the harness measured what it claims to.
struct MatchClientDetail {
    uint8_t seat = sim::kNoSeat;
    bool synced = false;
    uint64_t pumps = 0;
    LinkConditions up, down;                 // exactly as connected, seeds included
    uint64_t upPackets = 0, downPackets = 0; // packets the links carried, lost ones included (ENet: datagrams)
    double upKbpsPeak = 0, downKbpsPeak = 0;
    ClientStats stats;
    uint32_t visibleJumps = 0;  // the own kart's, after smoothing
    size_t confirmedEvents = 0; // distinct events the client's ledger confirmed
    // The ticks of every replay, corrections and resyncs: their sum is stats.replayedTicks.
    std::vector<uint32_t> replayLengths;
    ClientLinkStats serverSide; // what the server counted for this client's link, found by seat
    // M3: the distinct KartWrecked and LootPicked events the client's ledger confirmed, and its wrecks (tallyWrecks).
    uint32_t confirmedWrecks = 0, confirmedPickups = 0;
    WreckTally wrecks;
};

struct MatchRunDetail {
    uint64_t serverPumps = 0; // virtual and ENet modes: the real-time server pumps itself, on its thread
    int64_t elapsedUs = 0;    // the clock's reading at the end: serverPumps x kVirtualPumpStepUs in virtual mode
    size_t serverEvents = 0;
    std::vector<MatchClientDetail> clients; // in connect order
    AuditInput audit;                       // everything the audit saw
    // In virtual and ENet modes, as a real-time server is gone with its thread: the server's world when the run ended,
    // and the farthest any kart was from the open site's centre, on any tick (the scripted drivers herd the karts to
    // it: 36.4 m is the worst a 12-tick-late brain reaches, so a bound of 50 m is the check that the loop closes).
    std::optional<sim::WorldState> serverFinal;
    float farthestFromCentreM = 0;
    // M4, per seat, every seat: the server's events tallied (tallySeats), and the longest stuck run in seconds (D15's
    // rule; virtual mode only).
    std::array<uint32_t, sim::kMaxKarts> seatKills{}, seatDeaths{}, seatPickups{};
    std::array<double, sim::kMaxKarts> seatMaxStuckSeconds{}, seatMaxLoiterSeconds{}; // loiter: Task 6
};

// What the server's events show per seat: a KartWrecked is seatA's death and, credited, seatB's kill; one with cause
// Void and no credit is also seatA's environment death; a LootPicked is seatA's pickup.
struct SeatTally {
    std::array<uint32_t, sim::kMaxKarts> kills{}, deaths{}, envDeaths{}, pickups{};
};
[[nodiscard]] SeatTally tallySeats(std::span<const sim::SimEvent> events);

// Review M11: the server's KartWrecked events with a tick at most judgedUpTo that `shown`, the KartWrecked events one
// client played, lacks. An event is known by its whole value, as the client's ledger knows it.
[[nodiscard]] uint32_t countUnshownWrecks(std::span<const sim::SimEvent> server, int64_t judgedUpTo,
                                          std::vector<sim::SimEvent> shown);

// Runs a match. MatchConfig::expectedSeats is clients + serverSeats, so the tick clock starts when everyone is seated.
// Options that cannot run (no seat, more than eight, bots or client bots with no factory, bots in real time, ENet in
// real time) log an error and return a report that fails budgetsOk(); so does an ENet run whose sockets cannot be
// opened. `detail`, if given, receives what the report was made from.
[[nodiscard]] MatchRunReport runLoopbackMatch(const MatchRunOptions& o, MatchRunDetail* detail = nullptr);

// The most a link carried in any 1 s window, from the cumulative wire-byte count sampled as time goes on (nowUs is the
// clock's reading, and the counts never go down). The counters are settled when a packet is sent, lost ones included,
// so this is a send-side figure, conservative against what the receiver gets (Task 6's link statistics).
class PeakMeter {
  public:
    void sample(int64_t nowUs, uint64_t cumulativeBytes);
    // kbit/s of the worst full second seen; of samples that span less than one, everything they carried, taken as one
    // second's.
    [[nodiscard]] double peakKbps() const;

  private:
    std::deque<std::pair<int64_t, uint64_t>> samples_; // the window: one at or before its start, then every later one
    uint64_t firstBytes_ = 0, lastBytes_ = 0;
    double peak_ = 0;
    bool sawFullWindow_ = false;
};

// Two figures of the report, on their own so that a test checks them on numbers it chose.
// The 95th percentile by nearest rank: the smallest value that at least 95% of the sample is at or below; 0 for none.
[[nodiscard]] float percentile95(std::vector<float> values);
// `jumps` per 10 s of a match of `matchTicks` ticks; 0 for a match of none.
[[nodiscard]] float jumpsPer10s(uint32_t jumps, sim::Tick matchTicks);

// The command line of `kartrush --sim-match` (SimMatch.cpp):
//   --seconds N (180)  --bots N (0)  --clients N (8 - bots)  --rtt-ms N (150)  --jitter-ms N (20, so +-10 each way)
//   --loss-pct N (2)  --fire-every N (120; 0 never fires)  --realtime  --seed N (1)
//   --combat (v1's match, v1MatchRules: all 8 weapons from the boxes; it ends 3 s before the run; not with --realtime)
//   --bot-skill easy|normal|hard (the --bots seats are bots of that level; needs --bots N >= 1, not with --realtime)
//   --arena proving-grounds|lava-isle|sky-docks (M6 Task 16; ArenaIds' names)
// A bad flag or value gives nullopt and a message in `error`.
[[nodiscard]] std::optional<MatchRunOptions> parseSimMatchArgs(std::span<const std::string_view> args,
                                                               std::string& error);
// Where the command's output goes: called with consecutive pieces of text.
using TextSink = std::function<void(std::string_view)>;
// Runs it and prints the report's JSON to `out`: 0 when budgetsOk(), 1 when not, 2 for a usage error (the message goes
// to the log, and nothing to `out`), which --bot-skill with no `bots` is. --help prints the usage to `out` and gives 0.
[[nodiscard]] int runSimMatchTo(std::span<const std::string_view> args, const TextSink& out,
                                const sim::BotFactory& bots = {});

} // namespace kr::net
