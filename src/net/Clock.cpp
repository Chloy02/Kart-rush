// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/Clock.hpp"

#include <cassert>
#include <chrono>

namespace kr::net {

int64_t SteadyClock::nowUs() const
{
    const auto sinceEpoch = std::chrono::steady_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::microseconds>(sinceEpoch).count();
}

int64_t ManualClock::nowUs() const
{
    return now_.load();
}

void ManualClock::advanceUs(int64_t us)
{
    // Everything that schedules by a Clock (tick deadlines, packet delivery, stall timers) assumes it is monotonic.
    assert(us >= 0 && "a Clock never goes backwards");
    now_.fetch_add(us);
}

} // namespace kr::net
