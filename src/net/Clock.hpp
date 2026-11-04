// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The time the netcode runs on. Servers, clients and transports read it through this interface, never from the system
// directly, so that a test drives a whole match in virtual time with a ManualClock and a real run uses a SteadyClock.
#pragma once

#include <atomic>
#include <cstdint>

namespace kr::net {

// A monotonic clock in microseconds: nowUs() never goes backwards. Its zero is the clock's own; only differences
// between two readings of one clock mean anything.
class Clock {
  public:
    virtual ~Clock() = default;
    [[nodiscard]] virtual int64_t nowUs() const = 0;
};

// The wall clock: std::chrono::steady_clock, which no time-zone or NTP adjustment moves. Every instance reads the same
// time.
class SteadyClock final : public Clock {
  public:
    [[nodiscard]] int64_t nowUs() const override;
};

// Virtual time for tests and headless runs: it starts at 0 and moves only when advanceUs is called. Atomic, so a test
// thread may advance it while a server thread reads it.
class ManualClock final : public Clock {
  public:
    [[nodiscard]] int64_t nowUs() const override;
    // us >= 0: a Clock never goes backwards.
    void advanceUs(int64_t us);

  private:
    std::atomic<int64_t> now_{0};
};

} // namespace kr::net
