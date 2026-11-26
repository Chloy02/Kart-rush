// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/client/EventLedger.hpp"

namespace kr::net {

namespace {

// No match lasts 2^31 ticks (414 days), so a horizon this far out is a wrapped subtraction, not a time.
constexpr sim::Tick kWrappedTick = 1u << 31;

// The smallest event of a tick: SimEvent orders field by field, tick first, and zero is each field's minimum. The
// first key at or after `tick` in the map is lower_bound of this.
sim::SimEvent firstEventOf(sim::Tick tick)
{
    return sim::SimEvent{.tick = tick, .kind = sim::EventKind{0}, .seatA = 0, .seatB = 0, .reserved = 0, .entity = 0};
}

} // namespace

// The tick is the one stepped; every event names its own, and that is what the ledger keys by.
void EventLedger::onPredicted(sim::Tick /*tick*/, std::span<const sim::SimEvent> events)
{
    for (const sim::SimEvent& e : events) {
        const auto [it, inserted] = known_.try_emplace(e);
        if (inserted)
            actions_.push_back({LedgerActionKind::Play, e});
        if (replaying_)
            it->second.lastReplay = replayId_;
    }
}

void EventLedger::beginReplay(sim::Tick fromTick)
{
    replaying_ = true;
    replayFrom_ = fromTick;
    ++replayId_;
}

void EventLedger::endReplay(sim::Tick judgeBefore)
{
    if (!replaying_)
        return;
    replaying_ = false;

    for (auto it = known_.lower_bound(firstEventOf(replayFrom_)); it != known_.end() && it->first.tick < judgeBefore;) {
        if (it->second.confirmed || it->second.lastReplay == replayId_) {
            ++it;
            continue;
        }
        actions_.push_back({LedgerActionKind::Cancel, it->first});
        it = known_.erase(it);
    }
}

void EventLedger::cancelUnconfirmedBefore(sim::Tick horizon)
{
    if (horizon >= kWrappedTick)
        return;
    // The map is ordered by tick first, so the keys below the horizon are a prefix of it.
    for (auto it = known_.begin(); it != known_.end() && it->first.tick < horizon;) {
        if (it->second.confirmed) {
            ++it;
            continue;
        }
        actions_.push_back({LedgerActionKind::Cancel, it->first});
        it = known_.erase(it);
    }
}

void EventLedger::onConfirmed(std::span<const sim::SimEvent> events)
{
    for (const sim::SimEvent& e : events) {
        const auto [it, inserted] = known_.try_emplace(e);
        if (inserted)
            actions_.push_back({LedgerActionKind::Play, e});
        if (!it->second.confirmed) {
            it->second.confirmed = true;
            actions_.push_back({LedgerActionKind::Confirm, e});
        }
    }
}

std::span<const LedgerAction> EventLedger::actions() const
{
    return actions_;
}

void EventLedger::clearActions()
{
    actions_.clear();
}

void EventLedger::forgetBefore(sim::Tick tick)
{
    if (tick >= kWrappedTick)
        return;
    known_.erase(known_.begin(), known_.lower_bound(firstEventOf(tick)));
}

size_t EventLedger::size() const
{
    return known_.size();
}

std::optional<sim::Tick> EventLedger::oldestKeyTick() const
{
    if (known_.empty())
        return std::nullopt;
    return known_.begin()->first.tick;
}

} // namespace kr::net
