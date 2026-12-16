// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What happened during a tick, for the network and the presentation: ADR-004's tick-stamped events, named by stable
// ids only (seats and entity ids), so that the server's and a client's copies of one event compare equal.
#pragma once

#include "sim/SimTypes.hpp"

#include <array>
#include <compare>
#include <cstdint>
#include <span>
#include <type_traits>

namespace kr::sim {

enum class EventKind : uint8_t {
    KartBump = 1,
    EntitySpawned = 2,
    EntityDespawned = 3,
    EntityHitKart = 4,
    EntityEvicted = 5,
    // M3 (D10). KartWrecked: seatA the victim, seatB the credited seat or kNoSeat, reserved the DamageCause.
    // LootPicked: seatA the picker, reserved the WeaponKind, entity the box's index. The wire's kind is a u4 since
    // protocol 4.
    KartWrecked = 6,
    LootPicked = 7
};

// What wrecked a kart: KartWrecked's `reserved`, and a DamageEntry's cause. M6 adds 6-9; the wire carries them
// since protocol 4 (u4 causes). A lava death is Void (D4).
enum class DamageCause : uint8_t {
    Stinger = 1,
    Rocket = 2,
    Mine = 3,
    Ram = 4,
    Void = 5,
    Shell = 6,  // M6: the Boomer's shell, direct or splash
    Frost = 7,  // M6: a Frost Blaster's shot
    Sentry = 8, // M6: a Sentry's round
    Shatter = 9 // M6: any hit on a frozen kart (D13)
};

// The whole struct is the ledger key: two events are the same event exactly when every field is equal, and they order
// field by field, tick first.
struct SimEvent {
    Tick tick = 0;
    EventKind kind{};
    uint8_t seatA = kNoSeat, seatB = kNoSeat, reserved = 0;
    uint32_t entity = 0; // an EntityId's value, or 0
    friend auto operator<=>(const SimEvent&, const SimEvent&) = default;
};
static_assert(sizeof(SimEvent) == 12 && std::is_trivially_copyable_v<SimEvent>);

inline constexpr int kMaxEventsPerTick = 32;

// One tick's events, at most kMaxEventsPerTick; a push beyond that is counted in dropped and lost.
struct EventBuffer {
    std::array<SimEvent, kMaxEventsPerTick> items{};
    uint32_t count = 0, dropped = 0; // dropped is gated in Task 22a

    // Back to a fresh buffer: no events, nothing dropped.
    void clear();
    // Appends e; when the buffer is full, drops e and counts it instead.
    void push(const SimEvent& e);
    // Sorts the events by value (operator<=>), never by push order: the order in which phases happen to emit them
    // must not reach the wire or the ledger.
    void sortCanonical();
    // The events, items[0, count).
    [[nodiscard]] std::span<const SimEvent> view() const;
};

} // namespace kr::sim
