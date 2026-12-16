// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/client/EventLedger.hpp"

#include <iterator>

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
void EventLedger::onPredicted(sim::Tick /*tick*/, std::span<const sim::SimEvent> events, bool certain)
{
    for (const sim::SimEvent& e : events) {
        const auto [it, inserted] = known_.try_emplace(e);
        Entry& entry = it->second;
        if (inserted && !certain && e.kind == sim::EventKind::KartWrecked) {
            entry.tentative = true; // D14: held, with no action
        } else if (inserted || (entry.tentative && certain)) {
            entry.tentative = false;
            actions_.push_back({LedgerActionKind::Play, e});
        }
        if (replaying_)
            entry.lastReplay = replayId_;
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

    for (auto it = known_.lower_bound(firstEventOf(replayFrom_)); it != known_.end();) {
        const Entry& entry = it->second;
        if (entry.confirmed || entry.lastReplay == replayId_ || (!entry.tentative && it->first.tick >= judgeBefore)) {
            ++it;
            continue;
        }
        it = drop(it);
    }
}

std::map<sim::SimEvent, EventLedger::Entry>::iterator EventLedger::drop(std::map<sim::SimEvent, Entry>::iterator it)
{
    if (it->second.tentative) {
        ++tentativeDropped_; // never shown, so nothing to take back
    } else {
        actions_.push_back({LedgerActionKind::Cancel, it->first});
    }
    return known_.erase(it);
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
        it = drop(it);
    }
}

void EventLedger::onConfirmed(std::span<const sim::SimEvent> events)
{
    for (const sim::SimEvent& e : events) {
        const auto [it, inserted] = known_.try_emplace(e);
        if (inserted || it->second.tentative) {
            it->second.tentative = false;
            actions_.push_back({LedgerActionKind::Play, e});
        }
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

void EventLedger::promoteThrough(sim::Tick certainThrough)
{
    for (auto it = known_.begin(); it != known_.end() && it->first.tick <= certainThrough; ++it) {
        if (it->second.tentative) {
            it->second.tentative = false;
            actions_.push_back({LedgerActionKind::Play, it->first});
        }
    }
}

void EventLedger::dropTentativeBefore(sim::Tick tick)
{
    for (auto it = known_.begin(); it != known_.end() && it->first.tick < tick;) {
        it = it->second.tentative ? drop(it) : std::next(it);
    }
}

std::optional<sim::Tick> EventLedger::tentativeWreckTick(uint8_t seat) const
{
    for (auto it = known_.rbegin(); it != known_.rend(); ++it) {
        if (it->second.tentative && it->first.seatA == seat) {
            return it->first.tick; // only a KartWrecked is ever tentative
        }
    }
    return std::nullopt;
}

uint32_t EventLedger::tentativeDropped() const
{
    return tentativeDropped_;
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
