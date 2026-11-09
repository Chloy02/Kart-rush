// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The server's event outbox, one per client (ADR-004: events are "repeated until acknowledged"). Events travel only in
// snapshots, on the unreliable snapshot channel, so reliability is built here: an event goes out once, is resent only
// when the ack of the snapshot that carried it is overdue, and waits its turn when a snapshot has no room for it. The
// outbox is bounded, and every event it has to give up on is counted, so that the gates can fail it.
#pragma once

#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace kr::net {

// The most events one snapshot carries (the packet-limit mechanism, ADR-004): the rest stay due for the next one.
inline constexpr int kMaxEventsPerSnapshot = 32;
// The most events waiting for their ack, per client. Beyond that the oldest is dropped and counted.
inline constexpr int kOutboxCapacity = 256;
// Three quarters of the capacity: the bound the gates assert on pendingHighWater(), so that a peak never gets close
// to dropping anything (B2).
inline constexpr int kOutboxHighWaterGate = 192;
// What an event waits beyond the round-trip time before it is resent: two ticks.
inline constexpr int64_t kResendSlackUs = 33'334;
// The round-trip time assumed until the first ack measures it, which then replaces it (RFC 6298, m1).
inline constexpr int64_t kInitialRttUs = 250'000;
// The oldest an event can be, in ticks since its own, when it is sent: the wire says its age in 10 bits (Task 14).
inline constexpr int kMaxEventAgeTicks = 1023;

class EventOutbox {
  public:
    // Queues an event, after every event already queued: callers push in tick order and, within a tick, in the
    // canonical order, and that is the order events are sent in. When the outbox is full, the oldest pending event is
    // dropped and counted in overflow().
    void push(const sim::SimEvent& e);

    // Writes the events due in the snapshot of `snapshotTick` into `out` and returns how many (at most 32). Never-sent
    // events come first, then those whose last send is at least resendTimeoutUs() old; each group oldest first. An
    // event more than kMaxEventAgeTicks older than the snapshot is dropped and counted in overflow(), because the wire
    // cannot say its age. Nothing else changes: asking twice gives the same answer until markSent or an ack.
    [[nodiscard]] int dueEvents(sim::Tick snapshotTick, int64_t nowUs,
                                std::span<sim::SimEvent, kMaxEventsPerSnapshot> out);

    // The snapshot of `snapshotTick` went out at `nowUs` with the first `count` events of the last dueEvents call; the
    // others stay due, still ahead of newer events (deferral, M1). Call it for every snapshot sent, with 0 when it
    // carried none, because the ack of any snapshot is a round-trip sample. It refers to the last dueEvents call only:
    // a second markSent for the same call carries nothing. The pairing is by call order: one dueEvents(S) for each
    // markSent, so a second dueEvents in between replaces the first one's list, and no markSent for a snapshot that was
    // not sent. `snapshotTick` must be the S that was given to dueEvents, and `nowUs` on the clock that onAck is given.
    void markSent(sim::Tick snapshotTick, int64_t nowUs, int count);

    // The client acknowledged the snapshot of `ackedSnapshot`, at `nowUs`: every event that snapshot carried is
    // delivered and forgotten. Each event remembers its last 4 carrying snapshots, so the ack of an older one, from a
    // resent event's fifth send on, delivers nothing. The first ack of each snapshot is a round-trip sample, and
    // repeats of it are not (acks are repeated in every input packet). The first sample replaces kInitialRttUs; later
    // ones move the estimate by an eighth of the difference (RFC 6298, m1).
    void onAck(sim::Tick ackedSnapshot, int64_t nowUs);

    // The client disconnected (Task 20, m15): nothing is pending or due, and the round-trip estimate starts over,
    // because the next client's link is unknown. The counters stay, so that a gate that reads them after a client left
    // still sees what happened.
    void clear();

    // The smoothed round-trip time plus two ticks.
    [[nodiscard]] int64_t resendTimeoutUs() const { return srttUs_ + kResendSlackUs; }
    // Events sent or not, waiting for an ack.
    [[nodiscard]] size_t pending() const { return count_; }
    // Events given up on: dropped for room, or too old for the wire. Any at all fails the budgets.
    [[nodiscard]] uint32_t overflow() const { return overflow_; }
    // Sends of an event that had been sent before.
    [[nodiscard]] uint32_t resent() const { return resent_; }
    // The most pending() has been, over the outbox's life.
    [[nodiscard]] size_t pendingHighWater() const { return highWater_; }

  private:
    // The snapshots an event remembers having ridden in. An ack of any of them delivers it.
    static constexpr size_t kCarriers = 4;
    // How many recent snapshots stay known for round-trip sampling: about 2 s at 30 snapshots per second, longer than
    // any ack worth measuring.
    static constexpr size_t kSnapshotRecords = 64;

    struct Entry {
        sim::SimEvent event{};
        uint64_t seq = 0;       // push order, never reused: how markSent finds an event again
        int64_t lastSentUs = 0; // meaningful once sent
        std::array<sim::Tick, kCarriers> carriers{};
        uint8_t carrierCount = 0, nextCarrier = 0; // a ring over carriers
        bool sent = false;
    };

    struct SnapshotRecord {
        sim::Tick tick = 0;
        int64_t sentUs = 0;
        bool valid = false, sampled = false;
    };

    void dropTooOld(sim::Tick snapshotTick);
    [[nodiscard]] Entry* findBySeq(uint64_t seq);
    SnapshotRecord* recordSnapshot(sim::Tick tick, int64_t nowUs);
    void sampleRtt(sim::Tick ackedSnapshot, int64_t nowUs);
    void countOverflow(const char* why);

    // Pending events, entries_[0, count_), in push order and so in ascending seq.
    std::array<Entry, kOutboxCapacity> entries_{};
    size_t count_ = 0;
    uint64_t nextSeq_ = 0;

    // The seqs of the last dueEvents call, in the order it returned them.
    std::array<uint64_t, kMaxEventsPerSnapshot> lastDue_{};
    int lastDueCount_ = 0;

    std::array<SnapshotRecord, kSnapshotRecords> records_{};
    size_t nextRecord_ = 0;

    int64_t srttUs_ = kInitialRttUs;
    bool haveRtt_ = false;

    uint32_t overflow_ = 0, resent_ = 0;
    size_t highWater_ = 0;
};

} // namespace kr::net
