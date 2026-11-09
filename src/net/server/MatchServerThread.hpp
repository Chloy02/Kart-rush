// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A MatchServer on its own thread with a fixed-step clock (ADR-004): the thread pumps the server about every
// millisecond, and the server runs the ticks that are due on the injected clock. The server, and so its Jolt world, is
// constructed on that thread, because a PhysicsWorld belongs to the thread that builds it (ADR-002 rule 6).
#pragma once

#include "net/Clock.hpp"
#include "net/server/MatchServer.hpp"
#include "net/transport/Transport.hpp"
#include "sim/SimTypes.hpp"

#include <atomic>
#include <cstdint>
#include <thread>
#include <utility>
#include <vector>

namespace kr::net {

// Called from one thread (the one that owns it) apart from tick(), which any thread may read. The transport and the
// clock must outlive it and be safe to use from the server thread: a LoopbackHub is (one mutex), and a SteadyClock and
// a ManualClock are.
class MatchServerThread {
  public:
    MatchServerThread(MatchConfig cfg, Transport& transport, const Clock& clock);
    // Stops and joins, as stop() does.
    ~MatchServerThread();

    MatchServerThread(const MatchServerThread&) = delete;
    MatchServerThread& operator=(const MatchServerThread&) = delete;

    // Both before start(); a later call, even after stop(), is refused and logged. The brain and the observer move to
    // the server thread, and the observer runs there.
    void setSeatBrain(uint8_t seat, SeatBrain brain);
    void setTickObserver(TickObserver observer);

    // Starts the thread, which builds the server and pumps it until stop(). Once only: a second call, while it runs or
    // after stop(), does nothing.
    void start();
    // Asks the thread to finish and joins it; the server is destroyed on the thread that built it. Idempotent, and a
    // no-op before start().
    void stop();

    // The server's next tick (the number of ticks run), as of its last pump. Safe to read from any thread, while the
    // thread runs; 0 before the match starts.
    [[nodiscard]] sim::Tick tick() const;

    // Valid after stop(): the server's figures as they were when the thread finished (M6). Before then they are empty
    // or zero, as the server's own belongs to the server thread.
    [[nodiscard]] std::vector<ClientLinkStats> linkStats() const;
    [[nodiscard]] uint32_t eventsDroppedInStep() const;
    [[nodiscard]] uint64_t ownerThreadViolations() const;

  private:
    void run();

    MatchConfig cfg_;
    Transport& transport_;
    const Clock& clock_;
    std::vector<std::pair<uint8_t, SeatBrain>> brains_; // set before start(), consumed by the thread
    TickObserver observer_;
    std::thread thread_;
    bool started_ = false; // start() has been called: owner thread only
    std::atomic<bool> stopRequested_{false};
    std::atomic<sim::Tick> tick_{0};
    // Written by the server thread just before it ends, read by the owner after join(), which orders the two.
    std::vector<ClientLinkStats> finalStats_;
    uint32_t finalEventsDropped_ = 0;
    uint64_t finalViolations_ = 0;
};

} // namespace kr::net
