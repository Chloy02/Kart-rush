// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/client/InputRecord.hpp"

#include "net/model/InputPipeline.hpp"

namespace kr::net {

InputRecord::Slot* InputRecord::claim(uint8_t seat, sim::Tick t)
{
    if (seat >= sim::kMaxKarts) {
        return nullptr;
    }
    Slot& slot = slots_[seat][t % kTicks];
    if (slot.has != 0 && slot.tick > t) {
        return nullptr; // the slot already belongs to a later lap: this tick has left the window
    }
    if (slot.has == 0 || slot.tick != t) {
        slot = Slot{};
        slot.tick = t;
    }
    return &slot;
}

void InputRecord::setOwn(sim::Tick t, sim::InputCmd c)
{
    Slot* slot = claim(ownSeat_, t);
    if (slot != nullptr && (slot->has & kOwn) == 0) {
        slot->own = canonicalInput(c);
        slot->has |= kOwn;
    }
}

void InputRecord::setApplied(uint8_t seat, sim::Tick t, sim::InputCmd c)
{
    Slot* slot = claim(seat, t);
    if (slot != nullptr && (slot->has & kApplied) == 0) {
        slot->applied = canonicalInput(c);
        slot->has |= kApplied;
    }
}

void InputRecord::setForwarded(uint8_t seat, sim::Tick t, sim::InputCmd c)
{
    Slot* slot = claim(seat, t);
    if (slot != nullptr && (slot->has & kForwarded) == 0) {
        slot->forwarded = canonicalInput(c);
        slot->has |= kForwarded;
    }
}

std::optional<sim::InputCmd> InputRecord::known(uint8_t seat, sim::Tick t) const
{
    if (seat >= sim::kMaxKarts) {
        return std::nullopt;
    }
    const Slot& slot = slots_[seat][t % kTicks];
    if (slot.has == 0 || slot.tick != t) {
        return std::nullopt;
    }
    if ((slot.has & kApplied) != 0) {
        return slot.applied;
    }
    if (seat == ownSeat_ && (slot.has & kOwn) != 0) {
        return slot.own;
    }
    if ((slot.has & kForwarded) != 0) {
        return slot.forwarded;
    }
    return std::nullopt;
}

InputRecord::Lookup InputRecord::best(uint8_t seat, sim::Tick t) const
{
    if (const std::optional<sim::InputCmd> c = known(seat, t)) {
        return {*c, false};
    }
    // The latest known input before t, as far back as the window holds: what the server's repeat rule would carry
    // forward, through however many ticks in between are unknown too.
    for (uint32_t back = 1; back < kTicks && back <= t; ++back) {
        if (const std::optional<sim::InputCmd> c = known(seat, t - back)) {
            return {sim::levelsOnly(*c), true};
        }
    }
    return {sim::InputCmd{}, true};
}

} // namespace kr::net
