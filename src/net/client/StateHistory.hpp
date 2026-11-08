// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The client's rollback history (ADR-004): the last 64 states it predicted, each with the inputs it was stepped on, so
// that a snapshot at tick S can be compared with what the client had at S and, on a mismatch, replayed from S.
#pragma once

#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"

#include <array>
#include <cstdint>
#include <type_traits>
#include <vector>

namespace kr::net {

inline constexpr int kHistoryTicks = 64;

struct HistoryEntry {
    sim::Tick tick = 0;
    sim::WorldState state; // at the start of `tick`, after any quantisation at that tick
    std::array<sim::InputCmd, sim::kMaxKarts> inputsUsed{}; // the inputs stepped from this state
    uint8_t guessedSeats = 0;                               // bit i: seat i's input was a hold-last-level guess
};
// A rollback copies entries by value.
static_assert(std::is_trivially_copyable_v<HistoryEntry>);

// A ring of the newest kHistoryTicks consecutive ticks. The held ticks are always one unbroken run, oldest() to
// newest(), and a tick's entry lives in slot tick % 64, so push, find and truncateAfter never move an entry.
class StateHistory {
  public:
    // The entries (about 220 KB) are on the heap, so a client or a test can hold a StateHistory by value on a small
    // stack, such as a Windows thread's.
    StateHistory();

    // Starts the entry for `tick` and returns it, zeroed but for its tick, for the caller to fill. The usual call is
    // newest() + 1, which overwrites the oldest entry once the ring is full. Any other tick keeps the run unbroken:
    //   - a tick already held rewrites it and drops every later one, which is how a replay writes the future again;
    //   - a tick before oldest() or beyond newest() + 1 (a resync) starts a new run at `tick`, dropping all the rest.
    // The reference stays valid until the next push or clear.
    HistoryEntry& push(sim::Tick tick);
    // The entry for `tick`, or nullptr when it is outside [oldest(), newest()] or the history is empty.
    [[nodiscard]] const HistoryEntry* find(sim::Tick tick) const;
    [[nodiscard]] HistoryEntry* find(sim::Tick tick);
    // Drops every entry after `tick`: a replay rewrites the future. A tick at or beyond newest() changes nothing; a
    // tick before oldest() empties the history.
    void truncateAfter(sim::Tick tick);
    // Drops everything.
    void clear();

    // The first and the last held tick; 0 when empty(), so check empty() first.
    [[nodiscard]] sim::Tick oldest() const;
    [[nodiscard]] sim::Tick newest() const;
    [[nodiscard]] bool empty() const;

  private:
    std::vector<HistoryEntry> ring_; // always kHistoryTicks entries
    sim::Tick newest_ = 0;           // meaningful only while count_ > 0
    uint32_t count_ = 0;             // held entries, 0 to kHistoryTicks
};

} // namespace kr::net
