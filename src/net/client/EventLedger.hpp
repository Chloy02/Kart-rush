// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The presentation ledger (ADR-001's contract, headless; the game app only renders its actions). The simulation runs
// ticks more than once: a rollback replays them, and the server repeats events until they are acknowledged. The ledger
// turns those streams into one decision per event: play it once, confirm it when the server agrees, and fade it out
// when a correction no longer produces it.
//
// An event is known by its whole SimEvent value (tick, kind, seats, entity), the ordered key of a std::map. Two
// events with every field equal are the same event, however often they are emitted.
//
// M5 D14: a predicted KartWrecked that is not yet certain is held tentative, with no action: it plays once it is
// certain (promoteThrough, or a certain re-emission) or confirmed (Play, then Confirm), and is dropped silently,
// counted in tentativeDropped(), when a replay no longer makes it, when it falls behind the reconciled snapshot
// unconfirmed (dropTentativeBefore), or at the cancel horizon. So a wreck the player sees is never taken back.
#pragma once

#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <vector>

namespace kr::net {

// What the presentation does with an event. Cancel fades out a predicted event that is no longer reproduced.
enum class LedgerActionKind : uint8_t { Play, Confirm, Cancel };
struct LedgerAction {
    LedgerActionKind kind{};
    sim::SimEvent event;
};

// How far past its tick an unconfirmed predicted event may stay before the client gives up on it (the delivery bound of
// the event outbox: the gated model bound of Task 9b's seeded capacity test, 1.5 s from an event's tick, not a
// guarantee).
inline constexpr sim::Tick kEventCancelHorizonTicks = 90; // 1.5 s at 60 Hz
// The ticks forgetBefore's horizon trails the client's history by (2 s, m23: the client passes predicted - 64 - 120).
// Why that is enough: a replay or resync keeps its snapshot S >= predicted - 63 (an older one is no longer in the
// history, so the client resyncs instead), so the forget horizon predicted - 184 is at most S - 120, which is below the
// cancel horizon S - 90: a key is cancelled before it can be forgotten.
inline constexpr sim::Tick kLedgerForgetMarginTicks = 120;
// A key must be cancelled before it is forgotten, or a mispredicted event would never fade.
static_assert(kEventCancelHorizonTicks < kLedgerForgetMarginTicks);

class EventLedger {
  public:
    // The client stepped a tick and these are its events. A key not seen before plays; a key already known (predicted,
    // or confirmed, or re-emitted by a replay) does nothing. Events carry their own tick, which is what they are keyed
    // by; `tick` is the tick that was stepped. During a replay, every key seen here counts as re-emitted.
    // M5 D14 (Task 6): with certain false, a new KartWrecked is held tentative, with no action, until promoteThrough or
    // a confirmation plays it, or a replay or the cancel horizon drops it silently. Other kinds ignore `certain`.
    void onPredicted(sim::Tick tick, std::span<const sim::SimEvent> events, bool certain = true);
    // M5 D14 (Task 6): tentative keys with tick <= certainThrough play.
    void promoteThrough(sim::Tick certainThrough);
    // M5 D14 (Task 6): tentative keys with tick < `tick` are dropped silently and counted. The client calls it at each
    // reconcile at S: the server's events before S came with the snapshot, so one still tentative there is not the
    // server's, and no replay from S will judge it.
    void dropTentativeBefore(sim::Tick tick);
    // M5 D14 (Task 6): the newest tentative wreck of `seat`; nullopt when it has none.
    [[nodiscard]] std::optional<sim::Tick> tentativeWreckTick(uint8_t seat) const;
    // M5 D14 (Task 6): tentative wrecks dropped without ever being shown.
    [[nodiscard]] uint32_t tentativeDropped() const;
    // The client is about to replay from fromTick to its present: restore, then step each tick again. A second
    // beginReplay without an endReplay starts the replay over.
    void beginReplay(sim::Tick fromTick);
    // The replay is over, and it ran its ticks up to judgeBefore (exclusive). Every predicted key in
    // [fromTick, judgeBefore) that is still unconfirmed and was not re-emitted since beginReplay is a Cancel, in event
    // order, and is forgotten, so a later re-emission plays again. Keys before fromTick, and keys at or after
    // judgeBefore, are not judged, because the replay did not run those ticks (N2: a resync that moves the clock back
    // runs them again later), and a confirmed key is never cancelled. The default judges every tick from fromTick on.
    // A tentative key (M5 D14) from fromTick on that was not re-emitted is dropped silently instead, judgeBefore or
    // not: it was never shown, so the re-run that N2 waits for can only bring it back as new. Does nothing when no
    // replay is open.
    void endReplay(sim::Tick judgeBefore = std::numeric_limits<sim::Tick>::max());
    // Predicted keys older than the replay window are never re-judged by a replay; only the server can confirm them.
    // The client (Task 21) cancels them once the outbox's gated delivery bound has passed (Task 9b's seeded capacity
    // gate holds every event to 1.5 s from its tick in the model: a bound it is tested against, not a guarantee), so
    // an older unconfirmed key is taken to have been mispredicted.
    // Predicted, unconfirmed keys with tick < horizon -> Cancel (a tentative one is dropped silently), in key order;
    // each such key is then erased, so a confirmation that still arrives later gives Play, then Confirm. The horizon is
    // exclusive, and a confirmed key is never cancelled. The caller passes `S - kEventCancelHorizonTicks` for a
    // processed snapshot at S; a horizon of 2^31 or more is an unsigned subtraction that wrapped (S < 90 early in a
    // match) and is ignored.
    void cancelUnconfirmedBefore(sim::Tick horizon);
    // The server's events, from a snapshot. A key already confirmed does nothing; a predicted key is confirmed; a key
    // the ledger has never seen (or has cancelled or forgotten) plays, then is confirmed.
    void onConfirmed(std::span<const sim::SimEvent> events);

    // The actions since the last clearActions, in the order they were decided, for the presentation to drain.
    [[nodiscard]] std::span<const LedgerAction> actions() const;
    void clearActions();

    // Forgets the keys with an event tick before `tick`, which bounds memory: the caller passes its present minus the
    // history and 2 s. A key forgotten is unknown again, so an event that old arriving afterwards would play, which
    // is why the horizon must be longer than any replay or resend. A tick of 2^31 or more can only be an unsigned
    // subtraction that wrapped (`predicted - 184` early in a match) and is ignored, so that one cannot wipe the ledger.
    void forgetBefore(sim::Tick tick);

    // The keys held, and the earliest of their ticks (nullopt when there are none): for the memory-bound gate.
    [[nodiscard]] size_t size() const;
    [[nodiscard]] std::optional<sim::Tick> oldestKeyTick() const;

  private:
    struct Entry {
        bool confirmed = false;
        bool tentative = false;  // M5 D14: a predicted KartWrecked not yet shown
        uint32_t lastReplay = 0; // the id of the last replay that emitted this key, 0 for none
    };

    // Erases the key: a Cancel for a shown one, a silent drop (counted) for a tentative one. Returns the next key.
    std::map<sim::SimEvent, Entry>::iterator drop(std::map<sim::SimEvent, Entry>::iterator it);

    std::map<sim::SimEvent, Entry> known_; // ordered, never keyed by address (ADR-002 rule 5)
    std::vector<LedgerAction> actions_;
    bool replaying_ = false;
    sim::Tick replayFrom_ = 0;
    uint32_t replayId_ = 0; // counts beginReplay calls, so an entry's lastReplay needs no clearing between replays
    uint32_t tentativeDropped_ = 0;
};

} // namespace kr::net
