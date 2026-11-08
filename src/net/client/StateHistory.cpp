// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/client/StateHistory.hpp"

#include <algorithm>
#include <cstring>
#include <utility>

namespace kr::net {

namespace {
constexpr uint32_t kRing = static_cast<uint32_t>(kHistoryTicks);
} // namespace

StateHistory::StateHistory() : ring_(kRing) {}

HistoryEntry& StateHistory::push(sim::Tick tick)
{
    if (count_ > 0 && tick >= oldest() && tick <= newest_) {
        // Rewriting a held tick: it and everything after it go, and it comes back as the newest.
        count_ -= newest_ - tick;
    } else if (count_ > 0 && tick == newest_ + 1) {
        count_ = std::min(count_ + 1, kRing);
    } else {
        // Empty, or a tick that cannot join the run (a gap, or a rewind past the oldest): start a new run here.
        count_ = 1;
    }
    newest_ = tick;

    // Zeroed byte for byte (assigning HistoryEntry{} would leave the padding of whatever it was built on), so that
    // nothing of the tick this slot held 64 ticks ago can be read as this tick's state or inputs.
    HistoryEntry& entry = ring_[tick % kRing];
    std::memset(static_cast<void*>(&entry), 0, sizeof entry);
    entry.tick = tick;
    return entry;
}

const HistoryEntry* StateHistory::find(sim::Tick tick) const
{
    if (empty() || tick < oldest() || tick > newest_)
        return nullptr;
    return &ring_[tick % kRing];
}

HistoryEntry* StateHistory::find(sim::Tick tick)
{
    return const_cast<HistoryEntry*>(std::as_const(*this).find(tick));
}

void StateHistory::truncateAfter(sim::Tick tick)
{
    if (empty() || tick >= newest_)
        return;
    if (tick < oldest()) {
        count_ = 0;
        return;
    }
    count_ -= newest_ - tick;
    newest_ = tick;
}

void StateHistory::clear()
{
    count_ = 0;
}

sim::Tick StateHistory::oldest() const
{
    return empty() ? 0 : newest_ - (count_ - 1);
}

sim::Tick StateHistory::newest() const
{
    return empty() ? 0 : newest_;
}

bool StateHistory::empty() const
{
    return count_ == 0;
}

} // namespace kr::net
