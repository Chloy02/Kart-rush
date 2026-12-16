// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The audits of a loopback match (Task 22a): what the server and the clients logged, checked against each other after
// the run. They are the end-to-end form of ADR-004's rollback rule: a client that predicted a window on exactly the
// inputs the server ran, from a state the server also had, must land on the server's state, so a mismatch there is a
// bug in determinism, not a misprediction. The harness collects the logs (MatchHarness.hpp); tests feed it synthetic
// ones.
#pragma once

#include "net/client/EventLedger.hpp"
#include "net/client/PredictedClient.hpp"
#include "net/server/MatchServer.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/match/MatchState.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace kr::net {

// An event that is this many ticks older than the end of the match has been delivered to every client: 2 s, longer than
// the outbox's 1.5 s delivery bound (kEventCancelHorizonTicks) and than any resend after a lost snapshot. Later events
// may legitimately be in flight when the match stops, so the audit leaves them out.
inline constexpr sim::Tick kEventAuditHorizonTicks = 120;

// What the harness collected through the server's observer and the clients' logs.
struct AuditInput {
    // One record per tick the server ran, and every event those ticks produced.
    std::vector<ServerTickRecord> serverTicks;
    std::vector<sim::SimEvent> serverEvents;
    // The seats the server drives itself (bit i: seat i has a brain).
    uint8_t serverDrivenSeats = 0;
    struct Client {
        uint8_t seat = 0;
        // Every simulated tick in the order logged, replays included: the entry logged last for a tick is the one that
        // stands (TickLogEntry::pass).
        std::vector<TickLogEntry> ticks;
        std::vector<ReconcileRecord> reconciles;
        // The events this client's ledger confirmed (its Confirm actions), in any order and with repeats.
        std::vector<sim::SimEvent> confirmed;
    };
    std::vector<Client> clients;
    // The number of ticks the server ran.
    sim::Tick endTick = 0;
};

struct AuditResult {
    // StateMismatch windows that predicted on the server's own inputs and still missed the server's state.
    uint32_t spuriousCorrections = 0;
    // StateMismatch windows the audit cannot judge: a seat joined in them, the seat masks differ, or a log is missing.
    uint32_t excludedWindows = 0;
    // Inputs of server-driven seats that clients had to guess, summed over clients and ticks, from tick 0.
    uint32_t botGuesses = 0;
    // Every client confirmed exactly the server's events, up to kEventAuditHorizonTicks before the end. True when there
    // is no client.
    bool eventsAgree = false;
};

// The audit rules (Task 22a, finding 2):
//
//   Spurious. A reconcile at S with trigger StateMismatch, whose previous reconcile is at P, is spurious when for every
//   tick t in [P, S) the client's last-logged inputs equal the server's applied inputs, for every seat the server
//   occupies (the step ignores an empty seat's input), and the client's occupiedSeats equals the server's. The state at
//   P was the server's, so such a window cannot predict S wrongly. A window of no ticks (P == S) is vacuously so.
//   InputMismatch, Resync and FirstSync reconciles are never spurious: the first two are a replay for an input
//   guessed wrong, which is the protocol working, and the other two restart from the server's state.
//
//   Excluded. A StateMismatch window in which a seat joined (joinedSeats != 0 on a tick in (P, S]: a join on P is in
//   the snapshot at P already) or the seat masks differ. It is counted and not judged. So is one with a missing log
//   entry.
//
//   Bot guess. Every (client, tick, seat) at which the last pass guessed a server-driven seat's input, from tick 0:
//   the brains plan before tick 0, but a client only learns what they planned from the relay and the snapshots.
//
//   Events agree. For every client, the confirmed events with a tick at or before endTick - 120 are exactly the
//   server's events with a tick at or before it.
[[nodiscard]] AuditResult auditMatch(const AuditInput& in);

// ---- M3: the combat figures (Task 13) ----

// What a match's events show: every KartWrecked is a death, a credited one (seatB a seat) a kill, a DamageCause::Void
// one a void death; every LootPicked is a pickup.
struct CombatTally {
    uint32_t kills = 0, deaths = 0, voidDeaths = 0, pickups = 0;
};
[[nodiscard]] CombatTally tallyCombat(std::span<const sim::SimEvent> events);

// The weapons in use in a world, bit k for WeaponKind k: a Stinger firing, a Spike Ring or an Overdrive on, or one of
// their entities in it (a rocket, a mine, a Boomer's shell, a Frost shot, a Sentry). M6 Task 16: a u16, so that
// Sentry's bit 8 counts.
[[nodiscard]] uint16_t weaponsInUse(const sim::WorldState& w);

// A client's wrecks, from its ledger's actions, added to `into`. Predicted: a KartWrecked played before the server
// confirmed it, which is every Play but one followed at once by its own Confirm (how the ledger plays an event the
// server told it of first). Cancelled: one faded out, a false wreck.
struct WreckTally {
    uint32_t predicted = 0, cancelled = 0;
};
void tallyWrecks(std::span<const LedgerAction> actions, WreckTally& into);

// Two match blocks give the same standings at `tick`, a tick at or after both of theirs: every seat's score, deaths
// and respawn point, and every box's readiness at `tick`. Readiness, not the ready tick: a box that became ready
// between the two states' ticks is written 0 in the later one only (review minor 1).
[[nodiscard]] bool matchBlocksAgree(const sim::MatchState& a, const sim::MatchState& b, sim::Tick tick);

} // namespace kr::net
