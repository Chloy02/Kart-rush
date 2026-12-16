// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Digests of a match's outcome that can be compared across processes and platforms (M5 D18): kartrush-server's report,
// the Room's, and each --net-client's must agree. FNV-1a over explicit little-endian field bytes, never over memory.
#pragma once

#include "sim/Events.hpp"
#include "sim/match/MatchState.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>
#include <vector>

namespace kr::net {

namespace detail {

inline constexpr uint64_t kFnvOffset = 14'695'981'039'346'656'037u, kFnvPrime = 1'099'511'628'211u;

// Folds the bytes of `value`, least significant first, into an FNV-1a hash.
template <typename T> constexpr uint64_t fnv(uint64_t hash, T value)
{
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        hash = (hash ^ static_cast<uint8_t>(static_cast<uint64_t>(value) >> (8 * i))) * kFnvPrime;
    }
    return hash;
}

} // namespace detail

// FNV-1a over the KartWrecked and LootPicked events, sorted by their SimEvent order, each as its fields' bytes.
[[nodiscard]] inline uint64_t eventsDigest(std::span<const sim::SimEvent> events)
{
    std::vector<sim::SimEvent> combat;
    std::copy_if(events.begin(), events.end(), std::back_inserter(combat), [](const sim::SimEvent& e) {
        return e.kind == sim::EventKind::KartWrecked || e.kind == sim::EventKind::LootPicked;
    });
    std::sort(combat.begin(), combat.end());
    uint64_t hash = detail::kFnvOffset;
    for (const sim::SimEvent& e : combat) {
        hash = detail::fnv(hash, e.tick);
        hash = detail::fnv(hash, static_cast<uint8_t>(e.kind));
        hash = detail::fnv(hash, e.seatA);
        hash = detail::fnv(hash, e.seatB);
        hash = detail::fnv(hash, e.reserved);
        hash = detail::fnv(hash, e.entity);
    }
    return hash;
}

// FNV-1a over every seat's score and deaths, in seat order.
[[nodiscard]] inline uint64_t standingsDigest(const sim::MatchState& match)
{
    uint64_t hash = detail::kFnvOffset;
    for (const sim::SeatScore& seat : match.seats) {
        hash = detail::fnv(hash, seat.score);
        hash = detail::fnv(hash, seat.deaths);
    }
    return hash;
}

} // namespace kr::net
