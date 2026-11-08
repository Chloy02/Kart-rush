// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The client's 64-tick rollback history (ADR-004): a ring of the states it predicted, keyed by tick.
#include "net/client/StateHistory.hpp"

#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <type_traits>

using kr::net::HistoryEntry;
using kr::net::kHistoryTicks;
using kr::net::StateHistory;
using kr::sim::InputCmd;
using kr::sim::Tick;

namespace kr::test {
namespace {

void pushRange(StateHistory& h, Tick first, Tick last)
{
    for (Tick t = first; t <= last; ++t)
        h.push(t);
}

bool isAllZeroBytes(const HistoryEntry& e)
{
    // A whole entry compared to a zeroed one would also compare padding; the state is what a rollback reads.
    std::array<std::byte, sizeof(kr::sim::WorldState)> zero{};
    return std::memcmp(&e.state, zero.data(), zero.size()) == 0;
}

} // namespace
} // namespace kr::test

TEST_SUITE("net/client-state") {
TEST_CASE("history: the ring holds 64 ticks and forgets the oldest")
{
    static_assert(kHistoryTicks == 64);
    StateHistory h;
    CHECK(h.empty());

    kr::test::pushRange(h, 0, 69);

    CHECK_FALSE(h.empty());
    CHECK(h.oldest() == 6);
    CHECK(h.newest() == 69);
    CHECK(h.find(5) == nullptr);
    CHECK(h.find(70) == nullptr);
    for (Tick t = 6; t <= 69; ++t) {
        const HistoryEntry* e = h.find(t);
        REQUIRE(e != nullptr);
        CHECK(e->tick == t);
    }
}

TEST_CASE("history: exactly 64 pushes keep tick 0, the 65th evicts it")
{
    StateHistory h;
    kr::test::pushRange(h, 0, 63);
    CHECK(h.oldest() == 0);
    CHECK(h.find(0) != nullptr);

    h.push(64);
    CHECK(h.oldest() == 1);
    CHECK(h.find(0) == nullptr);
    CHECK(h.find(64) != nullptr);
}

TEST_CASE("history: an empty history finds nothing and answers 0")
{
    StateHistory h;
    CHECK(h.empty());
    CHECK(h.find(0) == nullptr);
    CHECK(h.find(12345) == nullptr);
    CHECK(h.oldest() == 0);
    CHECK(h.newest() == 0);
    h.truncateAfter(10); // nothing to cut, and no crash
    CHECK(h.empty());
}

TEST_CASE("history: truncateAfter drops the future and keeps the past")
{
    StateHistory h;
    kr::test::pushRange(h, 0, 69);

    h.truncateAfter(40);

    CHECK(h.newest() == 40);
    CHECK(h.oldest() == 6);
    CHECK(h.find(40) != nullptr);
    CHECK(h.find(41) == nullptr);
    CHECK(h.find(69) == nullptr);

    // The replay then writes the ticks again, in order.
    HistoryEntry& again = h.push(41);
    CHECK(again.tick == 41);
    CHECK(h.newest() == 41);
    CHECK(h.oldest() == 6);
}

TEST_CASE("history: truncateAfter at or beyond the newest tick changes nothing")
{
    StateHistory h;
    kr::test::pushRange(h, 10, 20);

    h.truncateAfter(20);
    CHECK(h.newest() == 20);
    h.truncateAfter(500);
    CHECK(h.newest() == 20);
    CHECK(h.oldest() == 10);
}

TEST_CASE("history: truncateAfter at the oldest keeps one entry, before it keeps none")
{
    StateHistory h;
    kr::test::pushRange(h, 10, 20);

    h.truncateAfter(10);
    CHECK_FALSE(h.empty());
    CHECK(h.oldest() == 10);
    CHECK(h.newest() == 10);

    h.truncateAfter(9);
    CHECK(h.empty());
    CHECK(h.find(10) == nullptr);
}

TEST_CASE("history: a pushed entry is clean, never the leftovers of the tick it replaced")
{
    StateHistory h;
    HistoryEntry& first = h.push(0);
    first.state.tick = 777;
    first.state.rngInc = 0xDEADBEEF;
    first.inputsUsed[3] = InputCmd{5, 6, 7, 8};
    first.guessedSeats = 0xFF;
    kr::test::pushRange(h, 1, 63);

    // Tick 64 lands in tick 0's slot.
    const HistoryEntry& reused = h.push(64);

    CHECK(reused.tick == 64);
    CHECK(reused.guessedSeats == 0);
    CHECK(reused.inputsUsed[3] == InputCmd{});
    CHECK(kr::test::isAllZeroBytes(reused));
}

TEST_CASE("history: find returns the entry that push handed out, and writes through it persist")
{
    StateHistory h;
    HistoryEntry& pushed = h.push(30);
    pushed.state.tick = 30;
    pushed.guessedSeats = 0b101;

    HistoryEntry* found = h.find(30);
    REQUIRE(found != nullptr);
    CHECK(found == &pushed);

    found->inputsUsed[2].throttle = 100;
    const StateHistory& view = h;
    const HistoryEntry* constFound = view.find(30);
    REQUIRE(constFound != nullptr);
    CHECK(constFound->state.tick == 30);
    CHECK(constFound->guessedSeats == 0b101);
    CHECK(constFound->inputsUsed[2].throttle == 100);
    CHECK(view.find(31) == nullptr);
}

TEST_CASE("history: pushing a tick already held rewrites it and cuts everything after, as a replay does")
{
    StateHistory h;
    kr::test::pushRange(h, 0, 30);

    HistoryEntry& rewritten = h.push(20);

    CHECK(rewritten.tick == 20);
    CHECK(h.newest() == 20);
    CHECK(h.oldest() == 0);
    CHECK(h.find(21) == nullptr);
    CHECK(h.find(30) == nullptr);

    // The same on the newest tick, and on the oldest.
    h.push(20);
    CHECK(h.newest() == 20);
    h.push(0);
    CHECK(h.newest() == 0);
    CHECK(h.oldest() == 0);
}

TEST_CASE("history: a tick that is not the next one restarts the history there (a resync)")
{
    SUBCASE("ahead of the newest")
    {
        StateHistory h;
        kr::test::pushRange(h, 0, 9);
        h.push(100);
        CHECK(h.oldest() == 100);
        CHECK(h.newest() == 100);
        CHECK(h.find(9) == nullptr);
        CHECK(h.find(100) != nullptr);
        h.push(101);
        CHECK(h.oldest() == 100);
        CHECK(h.newest() == 101);
    }
    SUBCASE("before the oldest")
    {
        StateHistory h;
        kr::test::pushRange(h, 200, 300);
        h.push(3);
        CHECK(h.oldest() == 3);
        CHECK(h.newest() == 3);
        CHECK(h.find(300) == nullptr);
        CHECK(h.find(3) != nullptr);
    }
}

TEST_CASE("history: clear empties it, and the next push starts anywhere")
{
    StateHistory h;
    kr::test::pushRange(h, 0, 20);
    h.clear();
    CHECK(h.empty());
    CHECK(h.find(20) == nullptr);

    h.push(7);
    CHECK(h.oldest() == 7);
    CHECK(h.newest() == 7);
}

TEST_CASE("history: the ring is addressed by tick modulo 64, so a long run never mixes entries up")
{
    StateHistory h;
    for (Tick t = 0; t < 1000; ++t) {
        HistoryEntry& e = h.push(t);
        e.state.tick = t;
        e.inputsUsed[0].steer = static_cast<int8_t>(t % 100);
    }
    CHECK(h.oldest() == 1000 - static_cast<Tick>(kHistoryTicks));
    CHECK(h.newest() == 999);
    for (Tick t = h.oldest(); t <= h.newest(); ++t) {
        const HistoryEntry* e = h.find(t);
        REQUIRE(e != nullptr);
        CHECK(e->tick == t);
        CHECK(e->state.tick == t);
        CHECK(e->inputsUsed[0].steer == static_cast<int8_t>(t % 100));
    }
}

TEST_CASE("history: a history is copyable by value, and the copy is independent")
{
    StateHistory a;
    kr::test::pushRange(a, 0, 10);
    a.find(5)->guessedSeats = 3;

    StateHistory b = a;
    b.find(5)->guessedSeats = 9;
    b.truncateAfter(4);

    CHECK(a.find(5)->guessedSeats == 3);
    CHECK(a.newest() == 10);
    CHECK(b.newest() == 4);
}

static_assert(std::is_trivially_copyable_v<HistoryEntry>, "an entry is copied by value on every rollback");
} // TEST_SUITE("net/client-state")
