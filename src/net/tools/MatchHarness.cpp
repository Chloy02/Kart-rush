// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/tools/MatchHarness.hpp"

#include "core/FpEnv.hpp"
#include "core/Log.hpp"
#include "core/Vec3.hpp"
#include "net/Clock.hpp"
#include "net/client/EventLedger.hpp"
#include "net/server/EventOutbox.hpp"
#include "net/server/MatchServer.hpp"
#include "net/server/MatchServerThread.hpp"
#include "net/tools/NetemRelay.hpp"
#include "net/transport/EnetTransport.hpp"
#include "net/transport/UdpSocket.hpp"
#include "sim/Events.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/tools/ScriptedDriver.hpp"
#include "sim/world/Arenas.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <chrono>
#include <cmath>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <system_error>
#include <thread>
#include <type_traits>
#include <utility>

namespace kr::net {

namespace {

constexpr int64_t kUsPerSecond = 1'000'000;
// Real-time mode waits this long for the first tick: the server builds its Jolt world on its thread first, and every
// client has to be seated before the clock starts.
constexpr int64_t kRealtimeStartTimeoutUs = 60 * kUsPerSecond;
constexpr std::chrono::milliseconds kRealtimePumpInterval{1};
constexpr int kMaxSeats = sim::kMaxKarts;

// The client's input source: S1's scripted driver for its seat, made on the first call because the seat is known only
// after Welcome. The driver is made empty and moved in, so that a std::function copy never copies one that has run (a
// copy forks the LCG).
[[nodiscard]] LocalInputSource scriptedLocalInput(uint16_t firePressEveryTicks)
{
    return [driver = std::optional<sim::ScriptedDriver>{}, firePressEveryTicks](const sim::WorldState& predicted,
                                                                                uint8_t seat, sim::Tick tick) mutable {
        if (!driver) {
            driver.emplace(sim::mixedDriverFor(seat, sim::Site::Open, firePressEveryTicks));
        }
        return driver->think(predicted, seat, tick);
    };
}

// D17: a bot client's input source. The bot is made at the first call, as only then is the seat known, from `request`
// with that seat; copies of the std::function share it (BotDriver holds its brain by shared_ptr).
[[nodiscard]] LocalInputSource botLocalInput(sim::BotFactory bots, sim::BotRequest request)
{
    return [bots = std::move(bots), request, driver = sim::SeatDriver{}](const sim::WorldState& predicted, uint8_t seat,
                                                                         sim::Tick tick) mutable {
        if (!driver) {
            request.seat = seat;
            driver = bots(request);
        }
        return driver(predicted, seat, tick);
    };
}

// A server-side seat: a fresh driver of its own, per seat and per run. The match is on the open-site grid, which the
// driver's site has to agree with.
[[nodiscard]] SeatBrain scriptedBrain(uint8_t seat, uint16_t firePressEveryTicks)
{
    return
        [driver = sim::mixedDriverFor(seat, sim::Site::Open, firePressEveryTicks)](
            const sim::WorldState& w, uint8_t s, sim::Tick planTick) mutable { return driver.think(w, s, planTick); };
}

// What one client of the run collects. Held by pointer: the logs' callbacks keep its address.
struct ClientRun {
    std::unique_ptr<NetemRelay> relay; // ENet runs only: the client's way to the server (D16)
    std::unique_ptr<Transport> end;
    std::unique_ptr<PredictedClient> client;
    LinkConditions up, down;
    PeerId serverPeer = 0; // the server-side peer id of this client: the hub numbers them 1, 2, ... in connect() order
    PeakMeter upMeter, downMeter;
    uint64_t pumps = 0;
    AuditInput::Client audit;

    // The replays, by length. A replay logs its ticks under one pass number, in the pump that ran it; the same pass
    // number also tags the ticks that a backward resync later makes the clock run again, in later pumps, which are not
    // part of it.
    std::vector<uint32_t> replayLengths;
    uint32_t replayPass = 0, replayCount = 0;
    uint64_t replayPump = 0;
    double correctionMaxMs = 0; // the longest pump that replayed (MatchRunReport::correctionMaxMs)

    void noteTick(const TickLogEntry& entry)
    {
        audit.ticks.push_back(entry);
        if (entry.pass == 0) {
            return;
        }
        if (entry.pass != replayPass) {
            flushReplay();
            replayPass = entry.pass;
            replayPump = pumps;
        }
        if (pumps == replayPump) {
            ++replayCount;
        }
    }
    void flushReplay()
    {
        if (replayPass != 0) {
            replayLengths.push_back(replayCount);
        }
        replayPass = 0;
        replayCount = 0;
    }
    WreckTally wrecks;
    std::vector<float> showDelays;    // D17: per KartWrecked Play, predictedTick() - its tick at that pump
    std::vector<sim::SimEvent> shown; // review M11: every KartWrecked Play's event

    // The next pump clears the previous one's ledger actions, so they are read after every pump.
    void harvestConfirmed()
    {
        tallyWrecks(client->ledger().actions(), wrecks);
        for (const LedgerAction& action : client->ledger().actions()) {
            if (action.kind == LedgerActionKind::Confirm) {
                audit.confirmed.push_back(action.event);
            }
            if (action.kind == LedgerActionKind::Play && action.event.kind == sim::EventKind::KartWrecked) {
                showDelays.push_back(static_cast<float>(int64_t{client->predictedTick()} - int64_t{action.event.tick}));
                shown.push_back(action.event);
            }
        }
    }

    // What the link carried so far: the relay's datagrams in an ENet run, the hub link's packets otherwise.
    struct Carried {
        uint64_t upWire = 0, downWire = 0, upPackets = 0, downPackets = 0, lost = 0, oversize = 0;
    };
    [[nodiscard]] Carried carried(const LoopbackHub& hub) const
    {
        if (relay) {
            const NetemRelay::DirectionStats u = relay->up();
            const NetemRelay::DirectionStats d = relay->down();
            return {u.wireBytes(), d.wireBytes(), u.datagrams, d.datagrams, u.lost + d.lost, 0};
        }
        const LinkPairStats s = hub.stats(serverPeer);
        return {s.up.wireBytes(),
                s.down.wireBytes(),
                s.up.packetsSent,
                s.down.packetsSent,
                0,
                s.up.oversizeRejected + s.down.oversizeRejected};
    }
};

struct ServerFigures {
    sim::Tick ticks = 0;
    std::vector<ClientLinkStats> links;
    uint32_t eventsDropped = 0;
    uint64_t ownerThreadViolations = 0;
    std::optional<sim::WorldState> finalState;
};

[[nodiscard]] bool runnable(const MatchRunOptions& o)
{
    const bool seatsOk = o.clients >= 0 && o.serverSeats >= 0 && o.clients + o.serverSeats >= 1 &&
                         o.clients + o.serverSeats <= kMaxSeats;
    // 1 is no cadence: a press with no release before the next (ScriptedDriver).
    const bool fireOk = o.firePressEveryTicks != 1;
    const bool secondsOk = o.seconds > 0 && o.seconds <= 86'400;
    // A combat run reads the server's world for its standings, which a real-time server keeps on its own thread, and
    // a bot run its stuck runs; an ENet run pumps its server on this thread; bots need their factory.
    const bool modeOk =
        !(o.rules.combat && o.realtime) && !(o.botLevel && o.realtime) && !(o.network == Network::Enet && o.realtime);
    const bool botsOk = !(o.botLevel || o.clientBots) || static_cast<bool>(o.bots);
    const bool arenaOk = o.arenaId < sim::kArenaCount;
    return seatsOk && fireOk && secondsOk && modeOk && botsOk && arenaOk;
}

// The share of the seats' applied inputs, tick after tick, that equal the previous tick's (D9's repeat); 0 for none.
// Only the match's ticks, before `end` (Task 6; wave-A review M1): after it every bot's input is neutral, and would
// count as repeats.
[[nodiscard]] double inputRepeat(std::span<const ServerTickRecord> ticks, uint8_t seats, sim::Tick end)
{
    uint64_t pairs = 0, repeats = 0;
    for (size_t i = 1; i < ticks.size() && ticks[i].tick < end; ++i) {
        for (int seat = 0; seat < kMaxSeats; ++seat) {
            if (((seats >> seat) & 1u) != 0) {
                ++pairs;
                repeats += ticks[i].applied[seat].cmd == ticks[i - 1].applied[seat].cmd ? 1 : 0;
            }
        }
    }
    return pairs == 0 ? 0.0 : static_cast<double>(repeats) / static_cast<double>(pairs);
}

[[nodiscard]] std::vector<sim::SimEvent> distinctEvents(std::vector<sim::SimEvent> events)
{
    std::sort(events.begin(), events.end());
    events.erase(std::unique(events.begin(), events.end()), events.end());
    return events;
}

// One run's moving parts: the hub with the server's end and the clients', the logs of every side, and the figures taken
// from them at the end. The caller owns the clock and the server, which differ between the two modes, and gives the
// rig the server's figures once it has stopped.
class MatchRig {
  public:
    MatchRig(const MatchRunOptions& o, const Clock& clock) : o_(o), clock_(clock), hub_(clock)
    {
        NetAddress server;
        if (o.network == Network::Enet) {
            std::unique_ptr<EnetTransport> enet = EnetTransport::listen(loopbackAddress(0));
            if (!enet) {
                KR_LOG_ERROR("match harness: no ENet server on 127.0.0.1");
                return;
            }
            server = loopbackAddress(enet->localPort());
            serverEnd_ = std::move(enet);
        } else {
            serverEnd_ = hub_.listen();
        }
        const sim::BotRequest botRequest{.arena = &arena_,
                                         .rules = o.rules,
                                         .matchSeed = o.seed,
                                         .botMask = 0xFF,
                                         .level = o.clientBots.value_or(sim::BotLevel::Normal)};
        if (o.clientBots) {
            static_cast<void>(o.bots(botRequest)); // D17: the arena's graph is built here, before the clock runs
        }
        for (int i = 0; i < o.clients; ++i) {
            auto c = std::make_unique<ClientRun>();
            // Every link has its own random stream: one seed for two links loses the same packets on both (finding 24).
            c->up = o.up;
            c->up.seed = o.seed * 1000 + 2 * static_cast<uint64_t>(i);
            c->down = o.down;
            c->down.seed = o.seed * 1000 + 2 * static_cast<uint64_t>(i) + 1;
            if (o.network == Network::Enet) {
                c->relay = NetemRelay::open(server, c->up, c->down);
                c->end = c->relay ? EnetTransport::connect(c->relay->front()) : nullptr;
                if (!c->end) {
                    KR_LOG_ERROR("match harness: no relay or ENet client for client %d", i);
                    clients_.clear();
                    return;
                }
            } else {
                c->end = hub_.connect(c->up, c->down);
                c->serverPeer = static_cast<PeerId>(i + 1);
            }
            ClientConfig clientConfig; // the arena as the server's, or Welcome's check refuses the client (D5)
            clientConfig.arena = arena_;
            clientConfig.arenaId = o.arenaId;
            clientConfig.rules = o.rules;
            c->client = std::make_unique<PredictedClient>(clientConfig, *c->end, clock,
                                                          o.clientBots ? botLocalInput(o.bots, botRequest)
                                                                       : scriptedLocalInput(o.firePressEveryTicks));
            ClientRun* run = c.get();
            run->client->setTickLog([run](const TickLogEntry& entry) { run->noteTick(entry); });
            run->client->setReconcileLog([run](const ReconcileRecord& r) { run->audit.reconciles.push_back(r); });
            clients_.push_back(std::move(c));
        }
        ready_ = true;
    }

    MatchRig(const MatchRig&) = delete;
    MatchRig& operator=(const MatchRig&) = delete;

    // Every endpoint was made: false only when an ENet run's sockets could not be opened.
    [[nodiscard]] bool ready() const { return ready_; }

    [[nodiscard]] Transport& serverEnd() { return *serverEnd_; }

    [[nodiscard]] MatchConfig serverConfig() const
    {
        MatchConfig cfg;
        cfg.matchSeed = o_.seed;
        cfg.maxSeats = static_cast<uint8_t>(kMaxSeats);
        cfg.expectedSeats = static_cast<uint8_t>(o_.clients + o_.serverSeats);
        cfg.rules = o_.rules;
        cfg.arena = arena_;
        cfg.arenaId = o_.arenaId;
        return cfg;
    }

    // The brains and the observer, which the server takes before its first pump (MatchServer and MatchServerThread both
    // refuse them after).
    template <typename Server> void arm(Server& server)
    {
        // Bots are made here, on this thread, before the server starts (D14); the arena is read during the call only.
        const MatchConfig cfg = serverConfig();
        for (int seat = 0; seat < o_.serverSeats; ++seat) {
            const auto s = static_cast<uint8_t>(seat);
            if (o_.botLevel) {
                server.setSeatBrain(s, o_.bots({.arena = &cfg.arena,
                                                .handling = cfg.handling,
                                                .rules = cfg.rules,
                                                .matchSeed = cfg.matchSeed,
                                                .seat = s,
                                                .botMask = botMask(),
                                                .level = *o_.botLevel}));
            } else {
                server.setSeatBrain(s, scriptedBrain(s, o_.firePressEveryTicks));
            }
        }
        server.setTickObserver([this, &server](const ServerTickRecord& record, std::span<const sim::SimEvent> events) {
            capture_.serverTicks.push_back(record);
            capture_.serverEvents.insert(capture_.serverEvents.end(), events.begin(), events.end());
            // Only the virtual-mode server is read from here: the real-time one is the thread's, and not for this one.
            if constexpr (std::is_same_v<Server, MatchServer>) {
                noteDistancesFromCentre(server.state());
                noteStuckRuns(server.state());
                weaponsUsed_ |= weaponsInUse(server.state());
            }
        });
    }

    // The start of the links' meters: every counter is 0 at the clock's reading now.
    void startMeters()
    {
        const int64_t now = clock_.nowUs();
        for (auto& c : clients_) {
            c->upMeter.sample(now, 0);
            c->downMeter.sample(now, 0);
        }
    }

    // ENet runs: every relay, so that what fell due goes out, and what the server just sent is stamped with its time
    // of sending rather than its client's turn in the loop.
    void pumpRelays()
    {
        for (auto& c : clients_) {
            if (c->relay) {
                c->relay->pump(clock_.nowUs());
            }
        }
    }

    // Each client once, then every link's counters at the same reading. A relay is pumped either side of its client, so
    // that what the server and the client sent goes on its way now.
    void pumpClients()
    {
        for (auto& c : clients_) {
            ++c->pumps;
            if (c->relay) {
                c->relay->pump(clock_.nowUs());
            }
            const uint32_t replayedBefore = c->client->stats().replayedTicks;
            const auto start = std::chrono::steady_clock::now();
            c->client->pump();
            if (c->client->stats().replayedTicks != replayedBefore) {
                const std::chrono::duration<double, std::milli> took = std::chrono::steady_clock::now() - start;
                c->correctionMaxMs = std::max(c->correctionMaxMs, took.count());
            }
            if (c->relay) {
                c->relay->pump(clock_.nowUs());
            }
            c->harvestConfirmed();
        }
        const int64_t now = clock_.nowUs();
        for (auto& c : clients_) {
            const ClientRun::Carried link = c->carried(hub_);
            c->upMeter.sample(now, link.upWire);
            c->downMeter.sample(now, link.downWire);
        }
    }

    // Everything the run measured, from the server's figures and the clients' logs. Reads the links, so the caller
    // keeps the endpoints alive until it has returned.
    [[nodiscard]] MatchRunReport finish(ServerFigures server, uint64_t serverPumps, MatchRunDetail* detail)
    {
        MatchRunReport r;
        r.serverTicks = server.ticks;
        r.arenaId = o_.arenaId;
        r.clients = static_cast<uint32_t>(clients_.size());
        r.eventsDropped = server.eventsDropped;
        r.ownerThreadViolations = server.ownerThreadViolations;
        for (const ClientLinkStats& link : server.links) {
            r.oversizeFallbacks += link.oversizeFallbacks;
            r.deferredEvents += link.deferredEvents;
            r.skippedSnapshots += link.skippedSnapshots;
            r.eventOverflow += link.eventOverflow;
            r.pendingEventsHighWater = std::max(r.pendingEventsHighWater, link.pendingEventsHighWater);
        }

        AuditInput audit;
        audit.serverTicks = std::move(capture_.serverTicks);
        audit.serverEvents = std::move(capture_.serverEvents);
        audit.endTick = server.ticks;
        for (int seat = 0; seat < o_.serverSeats; ++seat) {
            audit.serverDrivenSeats = static_cast<uint8_t>(audit.serverDrivenSeats | (1u << seat));
        }
        const size_t serverEventCount = audit.serverEvents.size();

        // M3: the standings are judged once the match has been over for the events' delivery horizon (2 s), on the
        // server's world, which only a virtual-mode run has (runnable() refuses a real-time combat run).
        r.combat = o_.rules.combat;
        const sim::Tick serverTick = server.finalState ? server.finalState->tick : 0;
        r.standingsAgree = r.combat && server.finalState &&
                           int64_t{serverTick} >= int64_t{o_.rules.matchTicks} + int64_t{kEventAuditHorizonTicks};

        std::vector<float> correctionMeters;
        std::vector<float> replayLengths;
        std::vector<float> showDelays;
        std::vector<MatchClientDetail> details;
        uint32_t mostJumps = 0;
        r.network = o_.network;
        r.snapshotDelivery = clients_.empty() ? 0.0 : 1.0; // the worst client's, below
        uint64_t relayLost = 0, relayDatagrams = 0;
        for (auto& c : clients_) {
            c->flushReplay();
            const PredictedClient& client = *c->client;
            const ClientStats& stats = client.stats();
            const uint8_t seat = client.seat();
            r.clientsSynced += client.synced() ? 1 : 0;
            r.resyncs += stats.resyncs;
            r.stalls += stats.stalls;
            r.corrections += stats.corrections;
            r.eventsDropped += stats.eventsDropped;
            r.ownerThreadViolations += client.simulation().physics()->ownerThreadViolations();
            correctionMeters.insert(correctionMeters.end(), stats.localCorrectionMeters.begin(),
                                    stats.localCorrectionMeters.end());
            for (const uint32_t length : c->replayLengths) {
                replayLengths.push_back(static_cast<float>(length));
            }
            r.correctionMaxMs = std::max(r.correctionMaxMs, c->correctionMaxMs);
            const uint32_t jumps = seat < sim::kMaxKarts ? client.smoother().visibleJumps(seat) : 0;
            mostJumps = std::max(mostJumps, jumps);

            // The link's own count: a client whose peer id was read wrong sees stats(0) or another's, so a direction
            // that carried nothing is a failure of the measurement, not a quiet client.
            const ClientRun::Carried link = c->carried(hub_);
            r.oversizePackets += static_cast<uint32_t>(link.oversize);
            r.silentLinkDirections += (link.upPackets == 0 ? 1u : 0u) + (link.downPackets == 0 ? 1u : 0u);
            relayLost += link.lost;
            relayDatagrams += c->relay ? link.upPackets + link.downPackets : 0;
            r.upKbpsPeak = std::max(r.upKbpsPeak, c->upMeter.peakKbps());
            r.downKbpsPeak = std::max(r.downKbpsPeak, c->downMeter.peakKbps());

            MatchClientDetail d;
            d.seat = seat;
            d.synced = client.synced();
            d.pumps = c->pumps;
            d.up = c->up;
            d.down = c->down;
            d.upPackets = link.upPackets;
            d.downPackets = link.downPackets;
            d.upKbpsPeak = c->upMeter.peakKbps();
            d.downKbpsPeak = c->downMeter.peakKbps();
            d.stats = stats;
            d.visibleJumps = jumps;
            d.replayLengths = c->replayLengths;
            const std::vector<sim::SimEvent> confirmed = distinctEvents(c->audit.confirmed);
            d.confirmedEvents = confirmed.size();
            const CombatTally seen = tallyCombat(confirmed);
            d.confirmedWrecks = seen.deaths;
            d.confirmedPickups = seen.pickups;
            d.wrecks = c->wrecks;
            r.predictedWrecks += c->wrecks.predicted;
            r.cancelledWrecks += c->wrecks.cancelled;
            r.shownWrecks += static_cast<uint32_t>(c->showDelays.size());
            r.unshownWrecks += countUnshownWrecks(
                audit.serverEvents, int64_t{audit.endTick} - int64_t{kEventAuditHorizonTicks}, std::move(c->shown));
            showDelays.insert(showDelays.end(), c->showDelays.begin(), c->showDelays.end());
            r.tentativeWrecksDropped += stats.tentativeWrecksDropped;
            if (r.standingsAgree) {
                // A tick at or after both states of each comparison: the server's last, or the client's prediction.
                const sim::Tick at = std::max(serverTick, client.predicted().tick);
                r.standingsAgree = matchBlocksAgree(server.finalState->match, client.confirmedMatch(), at) &&
                                   matchBlocksAgree(server.finalState->match, client.predicted().match, at);
            }
            // The server counts a client's link by its seat, in seat order, and has none for a brain.
            const auto serverSide = std::find_if(server.links.begin(), server.links.end(),
                                                 [seat](const ClientLinkStats& s) { return s.seat == seat; });
            if (serverSide != server.links.end()) {
                d.serverSide = *serverSide;
            }
            const uint32_t snapshotsSent = d.serverSide.deltaSnapshots + d.serverSide.fullSnapshots;
            r.snapshotDelivery =
                std::min(r.snapshotDelivery, snapshotsSent == 0 || serverSide == server.links.end()
                                                 ? 0.0
                                                 : static_cast<double>(stats.snapshotsApplied) / snapshotsSent);
            details.push_back(std::move(d));

            c->audit.seat = seat;
            audit.clients.push_back(std::move(c->audit));
        }

        const AuditResult result = auditMatch(audit);
        r.spuriousCorrections = result.spuriousCorrections;
        r.excludedWindows = result.excludedWindows;
        r.botGuesses = result.botGuesses;
        r.eventsAgree = result.eventsAgree;
        r.correctionP95Meters = percentile95(correctionMeters);
        r.replayTicksP95 = percentile95(replayLengths);
        r.visibleJumpsPer10s = jumpsPer10s(mostJumps, server.ticks);
        r.wreckShowDelayP95Ticks = percentile95(showDelays);
        r.relayLossRate =
            relayDatagrams == 0 ? 0.0 : static_cast<double>(relayLost) / static_cast<double>(relayDatagrams);
        if (r.combat) {
            r.combatTally = tallyCombat(audit.serverEvents);
            r.weaponsUsed = static_cast<uint32_t>(std::popcount(weaponsUsed_));
        }

        // M4: the bot seats' figures (D15), from the server's events, its applied inputs and the stuck runs.
        const SeatTally seats = tallySeats(audit.serverEvents);
        if (o_.botLevel && o_.serverSeats > 0) {
            const auto n = static_cast<size_t>(o_.serverSeats);
            r.botSeats = static_cast<uint32_t>(n);
            r.botLevel = *o_.botLevel;
            r.botMinPickups = *std::min_element(seats.pickups.begin(), seats.pickups.begin() + n);
            for (size_t seat = 0; seat < n; ++seat) {
                r.botKills += seats.kills[seat];
                r.botEnvDeaths += seats.envDeaths[seat];
                r.botMaxStuckSeconds = std::max(r.botMaxStuckSeconds, longestStuck_[seat] / double{sim::kTickHz});
                r.botMaxLoiterSeconds = std::max(r.botMaxLoiterSeconds, longestLoiter_[seat] / double{sim::kTickHz});
            }
            // Per minute of match: the ticks run, and with combat no more than the match has.
            const sim::Tick matchTicks =
                r.combat ? std::min<sim::Tick>(server.ticks, o_.rules.matchTicks) : server.ticks;
            r.botKillsPerMinute =
                matchTicks == 0 ? 0.0 : r.botKills * 60.0 * sim::kTickHz / static_cast<double>(matchTicks);
            r.botInputRepeat =
                inputRepeat(audit.serverTicks, botMask(), r.combat ? o_.rules.matchTicks : sim::Tick{0xFFFFFFFFu});
        }

        if (detail != nullptr) {
            detail->serverPumps = serverPumps;
            detail->elapsedUs = clock_.nowUs();
            detail->serverEvents = serverEventCount;
            detail->clients = std::move(details);
            detail->audit = std::move(audit);
            detail->serverFinal = std::move(server.finalState);
            detail->farthestFromCentreM = farthestFromCentreM_;
            detail->seatKills = seats.kills;
            detail->seatDeaths = seats.deaths;
            detail->seatPickups = seats.pickups;
            for (size_t seat = 0; seat < longestStuck_.size(); ++seat) {
                detail->seatMaxStuckSeconds[seat] = longestStuck_[seat] / double{sim::kTickHz};
                detail->seatMaxLoiterSeconds[seat] = longestLoiter_[seat] / double{sim::kTickHz};
            }
        }
        return r;
    }

  private:
    // The server seats, bit s for seat s, when they are bots; 0 for scripted ones.
    [[nodiscard]] uint8_t botMask() const
    {
        return o_.botLevel ? static_cast<uint8_t>((1u << o_.serverSeats) - 1u) : uint8_t{0};
    }

    // D15's stuck runs, every seat (review I5): Driving, match-not-over ticks within kBotStuckRadiusM of the run's
    // start on the ground plane. Leaving the disc starts a new run there; anything else ends the run. The loiter runs
    // (Task 6; wave-A review I1) are the same within kBotLoiterRadiusM, which a kart circling one spot never leaves.
    void noteStuckRuns(const sim::WorldState& w)
    {
        const bool over = sim::matchOver(w, o_.rules);
        for (size_t seat = 0; seat < stuckRuns_.size(); ++seat) {
            const sim::KartState& kart = w.karts[seat];
            const bool live = kart.active != 0 && kart.life == sim::LifeState::Driving && !over;
            noteRun(stuckRuns_[seat], longestStuck_[seat], live, kart.position, kBotStuckRadiusM);
            noteRun(loiterRuns_[seat], longestLoiter_[seat], live, kart.position, kBotLoiterRadiusM);
        }
    }

    struct StuckRun {
        core::Vec3 start;
        sim::Tick ticks = 0; // 0: no run
    };
    static void noteRun(StuckRun& run, sim::Tick& longest, bool live, core::Vec3 at, float radius)
    {
        if (!live) {
            run.ticks = 0;
            return;
        }
        const float dx = at.x - run.start.x;
        const float dz = at.z - run.start.z;
        if (run.ticks == 0 || dx * dx + dz * dz > radius * radius) {
            run = {at, 0};
        }
        ++run.ticks;
        longest = std::max(longest, run.ticks);
    }

    void noteDistancesFromCentre(const sim::WorldState& w)
    {
        for (const sim::KartState& kart : w.karts) {
            if (kart.active != 0) {
                const float dx = kart.position.x - sim::proving::kOpenSiteCentre.x;
                const float dz = kart.position.z - sim::proving::kOpenSiteCentre.z;
                farthestFromCentreM_ = std::max(farthestFromCentreM_, std::sqrt(dx * dx + dz * dz));
            }
        }
    }

    struct Capture {
        std::vector<ServerTickRecord> serverTicks;
        std::vector<sim::SimEvent> serverEvents;
    };

    const MatchRunOptions& o_;
    const Clock& clock_;
    // MatchConfig's and ClientConfig's arena, and the bot clients' requests' (runnable() checked the id).
    const sim::ArenaDef arena_ = sim::arenaDef(static_cast<sim::ArenaId>(o_.arenaId));
    bool ready_ = false;
    LoopbackHub hub_;
    std::unique_ptr<Transport> serverEnd_;
    std::vector<std::unique_ptr<ClientRun>> clients_;
    // Written by the observer: on the server's thread in real-time mode, so read only after its stop().
    Capture capture_;
    float farthestFromCentreM_ = 0;
    uint16_t weaponsUsed_ = 0; // weaponsInUse of every tick of a virtual-mode server
    std::array<StuckRun, kMaxSeats> stuckRuns_{}, loiterRuns_{};
    std::array<sim::Tick, kMaxSeats> longestStuck_{}, longestLoiter_{}; // in ticks, per seat
};

// The figures of a server this thread owns (virtual and ENet modes), its world included.
[[nodiscard]] ServerFigures figuresOf(const MatchServer& server)
{
    ServerFigures figures;
    figures.ticks = server.tick();
    figures.links = server.linkStats();
    figures.eventsDropped = server.eventsDroppedInStep();
    figures.ownerThreadViolations = server.ownerThreadViolations();
    figures.finalState = server.state();
    return figures;
}

// On the wall clock: `pump`, then a millisecond's sleep, until the match has run `seconds` from the server's first tick
// (`serverTick` reads it), as the server's own real-time test measures it. The world is built and the clients are
// seated before that; a server that has not started within kRealtimeStartTimeoutUs ends the run.
template <typename Pump, typename ServerTick>
void pumpForMatch(const Clock& clock, double seconds, const Pump& pump, const ServerTick& serverTick)
{
    const int64_t waitStartUs = clock.nowUs();
    const auto matchUs = static_cast<int64_t>(seconds * static_cast<double>(kUsPerSecond));
    int64_t firstTickUs = -1;
    for (;;) {
        pump();
        const int64_t now = clock.nowUs();
        if (firstTickUs < 0 && serverTick() >= 1) {
            firstTickUs = now;
        }
        if (firstTickUs >= 0 && now - firstTickUs >= matchUs) {
            break;
        }
        if (firstTickUs < 0 && now - waitStartUs > kRealtimeStartTimeoutUs) {
            KR_LOG_ERROR("match harness: the server did not start its clock within 60 s");
            break;
        }
        std::this_thread::sleep_for(kRealtimePumpInterval);
    }
}

// Virtual time: this thread advances the clock and pumps the server and every client every kVirtualPumpStepUs.
MatchRunReport runVirtual(const MatchRunOptions& o, MatchRunDetail* detail)
{
    ManualClock clock; // before the rig's hub, and so before every endpoint that reads it
    MatchRig rig(o, clock);
    // On the heap: the server is about 250 KB.
    auto server = std::make_unique<MatchServer>(rig.serverConfig(), rig.serverEnd(), clock);
    rig.arm(*server);
    rig.startMeters();

    // The count goes with the call, not with the loop's bound: it is what tests hold to "once per millisecond".
    uint64_t serverPumps = 0;
    const auto pumpServer = [&server, &serverPumps] {
        server->pump();
        ++serverPumps;
    };
    const auto steps = static_cast<int64_t>(o.seconds * 1000.0 + 0.5);
    for (int64_t i = 0; i < steps; ++i) {
        clock.advanceUs(kVirtualPumpStepUs);
        pumpServer();
        rig.pumpClients();
    }
    return rig.finish(figuresOf(*server), serverPumps, detail);
}

// Real time: the server on its own thread and the wall clock, and this thread pumping the clients every millisecond.
MatchRunReport runRealtime(const MatchRunOptions& o, MatchRunDetail* detail)
{
    SteadyClock clock;
    MatchRig rig(o, clock);
    MatchServerThread thread(rig.serverConfig(), rig.serverEnd(), clock);
    rig.arm(thread);
    rig.startMeters();
    thread.start();
    pumpForMatch(clock, o.seconds, [&rig] { rig.pumpClients(); }, [&thread] { return thread.tick(); });
    // The server's figures are valid only once its thread is joined; the links are read before any endpoint goes.
    thread.stop();

    ServerFigures figures;
    figures.ticks = thread.tick();
    figures.links = thread.linkStats();
    figures.eventsDropped = thread.eventsDroppedInStep();
    figures.ownerThreadViolations = thread.ownerThreadViolations();
    return rig.finish(std::move(figures), 0, detail);
}

// ENet (D17): the wall clock, and this thread pumping the relays, the server, the relays again, then every client,
// every millisecond.
MatchRunReport runEnet(const MatchRunOptions& o, MatchRunDetail* detail)
{
    SteadyClock clock;
    MatchRig rig(o, clock);
    if (!rig.ready()) {
        return {};
    }
    auto server = std::make_unique<MatchServer>(rig.serverConfig(), rig.serverEnd(), clock);
    rig.arm(*server);
    rig.startMeters();
    uint64_t serverPumps = 0;
    pumpForMatch(
        clock, o.seconds,
        [&] {
            rig.pumpRelays();
            server->pump();
            ++serverPumps;
            rig.pumpRelays();
            rig.pumpClients();
        },
        [&server] { return server->tick(); });
    return rig.finish(figuresOf(*server), serverPumps, detail);
}

// ---- JSON ----

class JsonWriter {
  public:
    JsonWriter() : out_("{\n") {}

    void integer(const char* key, uint64_t value)
    {
        std::array<char, 24> buffer{};
        const char* end = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value).ptr;
        field(key, std::string_view(buffer.data(), static_cast<size_t>(end - buffer.data())));
    }
    // Fixed notation through to_chars, never printf's %f (the same digits on Linux and MinGW). A value that is not a
    // number, which no run makes, is written as null so that the object stays valid JSON.
    void fixed(const char* key, double value, int digits)
    {
        std::array<char, 64> buffer{};
        const auto result =
            std::to_chars(buffer.data(), buffer.data() + buffer.size(), value, std::chars_format::fixed, digits);
        const bool finite = value - value == 0.0; // false for NaN and for the infinities
        if (result.ec != std::errc{} || !finite) {
            field(key, "null");
            return;
        }
        field(key, std::string_view(buffer.data(), static_cast<size_t>(result.ptr - buffer.data())));
    }
    void boolean(const char* key, bool value) { field(key, value ? "true" : "false"); }
    // A string the caller knows needs no escaping.
    void text(const char* key, std::string_view value) { field(key, "\"" + std::string(value) + "\""); }

    [[nodiscard]] std::string finish()
    {
        out_ += "\n}";
        return std::move(out_);
    }

  private:
    // The comma goes before every field but the first, so the last has none.
    void field(const char* key, std::string_view text)
    {
        if (!first_) {
            out_ += ",\n";
        }
        first_ = false;
        out_ += "  \"";
        out_ += key;
        out_ += "\": ";
        out_ += text;
    }

    std::string out_;
    bool first_ = true;
};

} // namespace

void PeakMeter::sample(int64_t nowUs, uint64_t cumulativeBytes)
{
    if (samples_.empty()) {
        firstBytes_ = cumulativeBytes;
    }
    lastBytes_ = cumulativeBytes;
    samples_.emplace_back(nowUs, cumulativeBytes);
    // Keep exactly one sample at or before the window's start: the baseline.
    while (samples_.size() >= 2 && samples_[1].first <= nowUs - kUsPerSecond) {
        samples_.pop_front();
    }
    const auto [startUs, startBytes] = samples_.front();
    if (startUs <= nowUs - kUsPerSecond) {
        const double seconds = static_cast<double>(nowUs - startUs) / static_cast<double>(kUsPerSecond);
        peak_ = std::max(peak_, static_cast<double>(cumulativeBytes - startBytes) * 8.0 / 1000.0 / seconds);
        sawFullWindow_ = true;
    }
}

double PeakMeter::peakKbps() const
{
    return sawFullWindow_ ? peak_ : static_cast<double>(lastBytes_ - firstBytes_) * 8.0 / 1000.0;
}

float percentile95(std::vector<float> values)
{
    if (values.empty()) {
        return 0.0f;
    }
    std::sort(values.begin(), values.end());
    const size_t rank = (values.size() * 95 + 99) / 100; // ceil(0.95 n), 1-based
    return values[rank - 1];
}

float jumpsPer10s(uint32_t jumps, sim::Tick matchTicks)
{
    return matchTicks == 0
               ? 0.0f
               : static_cast<float>(static_cast<double>(jumps) * 10.0 * sim::kTickHz / static_cast<double>(matchTicks));
}

bool MatchRunReport::budgetsOk() const
{
    // The comparisons are written so that a NaN fails them.
    return clientsSynced >= clients && silentLinkDirections == 0 && resyncs == 0 && spuriousCorrections == 0 &&
           eventsAgree && downKbpsPeak <= kDownKbpsGate && upKbpsPeak <= kUpKbpsGate &&
           replayTicksP95 <= kReplayTicksP95Gate && oversizePackets == 0 && ownerThreadViolations == 0 &&
           eventOverflow == 0 && eventsDropped == 0 &&
           pendingEventsHighWater <= static_cast<size_t>(kOutboxHighWaterGate) &&
           (!combat || (standingsAgree && combatTally.deaths > 0 && combatTally.pickups > 0)) &&
           (botSeats == 0 || botBudgetsOk());
}

bool MatchRunReport::netemBudgetsOk() const
{
    // The comparisons are written so that a NaN fails them.
    return budgetsOk() && visibleJumpsPer10s <= 1.0f &&
           static_cast<double>(cancelledWrecks) <= kShownFalseWreckGate * static_cast<double>(shownWrecks) &&
           combatTally.deaths >= kMinServerWrecksGate && wreckShowDelayP95Ticks <= kWreckShowDelayP95GateTicks &&
           snapshotDelivery >= kSnapshotDeliveryGate && relayLossRate > 0.0 && unshownWrecks == 0;
}

bool MatchRunReport::weaponsOk() const
{
    return weaponsUsed == static_cast<uint32_t>(sim::kWeaponKinds - 1); // every kind but None
}

bool MatchRunReport::botBudgetsOk() const
{
    // The comparisons are written so that a NaN fails them.
    return botMaxStuckSeconds <= kBotStuckGateSeconds && botMaxLoiterSeconds <= kBotLoiterGateSeconds &&
           botEnvDeaths <= kBotEnvDeathsGate &&
           (!combat || (botKillsPerMinute >= kBotKillsPerMinuteGate && botMinPickups >= kBotPickupsGate));
}

SeatTally tallySeats(std::span<const sim::SimEvent> events)
{
    SeatTally t;
    for (const sim::SimEvent& e : events) {
        if (e.seatA >= sim::kMaxKarts) {
            continue;
        }
        if (e.kind == sim::EventKind::KartWrecked) {
            ++t.deaths[e.seatA];
            if (e.seatB < sim::kMaxKarts) {
                ++t.kills[e.seatB];
            } else if (e.reserved == static_cast<uint8_t>(sim::DamageCause::Void)) {
                ++t.envDeaths[e.seatA];
            }
        } else if (e.kind == sim::EventKind::LootPicked) {
            ++t.pickups[e.seatA];
        }
    }
    return t;
}

uint32_t countUnshownWrecks(std::span<const sim::SimEvent> server, int64_t judgedUpTo, std::vector<sim::SimEvent> shown)
{
    std::sort(shown.begin(), shown.end());
    uint32_t unshown = 0;
    for (const sim::SimEvent& e : distinctEvents({server.begin(), server.end()})) {
        unshown += e.kind == sim::EventKind::KartWrecked && int64_t{e.tick} <= judgedUpTo &&
                           !std::binary_search(shown.begin(), shown.end(), e)
                       ? 1
                       : 0;
    }
    return unshown;
}

bool MatchRunReport::provisionalTargetsMet() const
{
    return correctionP95Meters < 0.5f && visibleJumpsPer10s <= 1.0f;
}

std::string MatchRunReport::toJson() const
{
    JsonWriter j;
    j.text("arena", sim::arenaName(static_cast<sim::ArenaId>(arenaId))); // kebab names need no escaping
    j.integer("server_ticks", serverTicks);
    j.integer("clients_synced", clientsSynced);
    j.integer("resyncs", resyncs);
    j.integer("stalls", stalls);
    j.integer("corrections", corrections);
    j.integer("spurious_corrections", spuriousCorrections);
    j.integer("excluded_windows", excludedWindows);
    j.integer("bot_guesses", botGuesses);
    j.fixed("correction_p95_m", correctionP95Meters, 4);
    j.fixed("visible_jumps_per_10s", visibleJumpsPer10s, 3);
    j.fixed("replay_ticks_p95", replayTicksP95, 1);
    j.fixed("down_kbps_peak", downKbpsPeak, 3);
    j.fixed("up_kbps_peak", upKbpsPeak, 3);
    j.boolean("events_agree", eventsAgree);
    j.integer("event_overflow", eventOverflow);
    j.integer("events_dropped", eventsDropped);
    j.integer("oversize_packets", oversizePackets);
    j.integer("oversize_fallbacks", oversizeFallbacks);
    j.integer("deferred_events", deferredEvents);
    j.integer("skipped_snapshots", skippedSnapshots);
    j.integer("pending_events_high_water", pendingEventsHighWater);
    j.integer("owner_thread_violations", ownerThreadViolations);
    if (combat) {
        j.integer("kills", combatTally.kills);
        j.integer("deaths", combatTally.deaths);
        j.integer("void_deaths", combatTally.voidDeaths);
        j.integer("pickups", combatTally.pickups);
        j.integer("weapons_used", weaponsUsed);
        j.boolean("weapons_ok", weaponsOk());
        j.boolean("standings_agree", standingsAgree);
        j.integer("predicted_wrecks", predictedWrecks);
        j.integer("false_wrecks", cancelledWrecks);
        j.fixed("false_wreck_rate",
                predictedWrecks == 0 ? 0.0
                                     : static_cast<double>(cancelledWrecks) / static_cast<double>(predictedWrecks),
                4);
    }
    if (botSeats > 0) {
        j.integer("bot_seats", botSeats);
        j.text("bot_level", sim::botLevelName(botLevel));
        j.integer("bot_kills", botKills);
        j.fixed("bot_kills_per_min", botKillsPerMinute, 3);
        j.integer("bot_env_deaths", botEnvDeaths);
        j.fixed("bot_max_stuck_s", botMaxStuckSeconds, 3);
        j.fixed("bot_max_loiter_s", botMaxLoiterSeconds, 3);
        j.integer("bot_min_pickups", botMinPickups);
        j.fixed("bot_input_repeat", botInputRepeat, 4);
    }
    if (network == Network::Enet) {
        j.text("network", "enet");
        j.integer("shown_wrecks", shownWrecks);
        j.integer("tentative_wrecks_dropped", tentativeWrecksDropped);
        j.fixed("wreck_show_delay_p95_ticks", wreckShowDelayP95Ticks, 1);
        j.fixed("snapshot_delivery", snapshotDelivery, 4);
        j.fixed("relay_loss_rate", relayLossRate, 4);
        j.fixed("correction_max_ms", correctionMaxMs, 3);
    }
    j.boolean("budgets_ok", budgetsOk());
    j.boolean("provisional_targets_met", provisionalTargetsMet());
    return j.finish();
}

MatchRunReport runLoopbackMatch(const MatchRunOptions& o, MatchRunDetail* detail)
{
    if (!runnable(o)) {
        const char* const why = o.rules.combat && o.realtime               ? ", combat in real time"
                                : o.botLevel && o.realtime                 ? ", bots in real time"
                                : o.network == Network::Enet && o.realtime ? ", ENet in real time"
                                : (o.botLevel || o.clientBots) && !o.bots  ? ", bots with no factory"
                                : o.arenaId >= sim::kArenaCount            ? ", an arena id not in ArenaIds"
                                                                           : "";
        KR_LOG_ERROR("match harness: cannot run %d clients and %d server seats for %g s with a fire cadence of %u%s",
                     o.clients, o.serverSeats, o.seconds, static_cast<unsigned>(o.firePressEveryTicks), why);
        return {};
    }
    // This thread runs simulation code (the clients in every mode, the server in virtual and ENet modes): its own sim
    // state.
    const core::ScopedSimFpState fpState;
    if (o.network == Network::Enet) {
        return runEnet(o, detail);
    }
    return o.realtime ? runRealtime(o, detail) : runVirtual(o, detail);
}

} // namespace kr::net
