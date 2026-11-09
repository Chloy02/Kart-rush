// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the client knows about every seat's input, for the ticks it predicts and replays (Task 21, ADR-004). Prediction
// steps a tick on a guess for every input it has not been told yet, and a replay steps the same ticks again once the
// server has said more, so this is the one place that answers "which input for seat s at tick t?", and how sure it is.
//
// Three sources, strongest first:
//   applied    what a snapshot says the server applied at its tick S: authoritative and final. It can differ from what
//              the seat sent, as the server repeats the levels of an input that came too late and merges its late
//              edges.
//   known      the client's own input (setOwn) for its own seat, and for any seat the inputs the server forwarded:
//              relays and the held runs of a snapshot (setForwarded). First value wins, as on the server (a tick that
//              is sent twice with different values is ignored the second time); applied is first-wins too.
//   guess      none of the above: the levels of the latest known input before the tick (sim::levelsOnly, the server's
//              own repeat rule), so an edge is never guessed and a press never fires twice.
// Own and forwarded entries are kept apart, so that a hostile relay naming the client's own seat can never take the
// place of what the client sampled.
//
// Everything is kept for the newest 64 ticks of each seat: a tick whose slot a tick 64 later has taken is gone, and an
// older tick than a slot's is ignored. Plain data, used by one thread.
#pragma once

#include "sim/SimTypes.hpp"

#include <array>
#include <cstdint>
#include <optional>

namespace kr::net {

class InputRecord {
  public:
    // The seat setOwn() writes for. kNoSeat (the default) until the client has been given one; then setOwn does
    // nothing.
    explicit InputRecord(uint8_t ownSeat = sim::kNoSeat) : ownSeat_(ownSeat) {}
    void setOwnSeat(uint8_t seat) { ownSeat_ = seat; }
    [[nodiscard]] uint8_t ownSeat() const { return ownSeat_; }

    // The client's own canonical input for tick t (the value it sent, and stepped on).
    void setOwn(sim::Tick t, sim::InputCmd c);
    // From a snapshot: what the server applied to `seat` at tick t. Authoritative and final.
    void setApplied(uint8_t seat, sim::Tick t, sim::InputCmd c);
    // Held or relayed: the best known for `seat` at tick t unless the applied one is known. A seat out of range is
    // ignored, whatever it came with.
    void setForwarded(uint8_t seat, sim::Tick t, sim::InputCmd c);

    struct Lookup {
        sim::InputCmd cmd;
        bool guessed = false; // no source knew tick t: cmd is the levels of an earlier input (or all zero)
    };
    // applied > own (for the own seat) or forwarded > levelsOnly(the latest known before t). A seat out of range gets
    // an all-zero guess.
    [[nodiscard]] Lookup best(uint8_t seat, sim::Tick t) const;

  private:
    static constexpr uint32_t kTicks = 64;
    enum : uint8_t { kApplied = 1, kOwn = 2, kForwarded = 4 };
    struct Slot {
        sim::Tick tick = 0;
        uint8_t has = 0; // which of the three below are set; 0 means the slot is empty
        sim::InputCmd applied{}, own{}, forwarded{};
    };

    // The slot of (seat, t), claimed for t, or nullptr when t is older than the slot's tick (a lap behind) or the seat
    // is out of range.
    Slot* claim(uint8_t seat, sim::Tick t);
    // The known input (never a guess) of (seat, t).
    [[nodiscard]] std::optional<sim::InputCmd> known(uint8_t seat, sim::Tick t) const;

    uint8_t ownSeat_;
    std::array<std::array<Slot, kTicks>, sim::kMaxKarts> slots_{};
};

} // namespace kr::net
