// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M3 Task 6: the standings (D13): one row per active seat, score down, then deaths up; rows equal on both share a rank.
#include "sim/match/Standings.hpp"

#include "sim/SimTypes.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchState.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <vector>

using namespace kr::sim;

namespace {

[[nodiscard]] bool sameRow(const StandingRow& a, const StandingRow& b)
{
    return a.seat == b.seat && a.rank == b.rank && a.score == b.score && a.deaths == b.deaths;
}

} // namespace

TEST_SUITE("sim/standings") {
TEST_CASE("score down, deaths up, otherwise a shared rank; inactive seats are left out")
{
    std::array<KartState, kMaxKarts> karts{};
    for (KartState& k : karts) {
        clearKart(k);
    }
    for (const uint8_t seat : {0, 1, 2, 3, 5}) {
        placeKart(karts[seat], HandlingDef{}, {0.0f, 0.6f, 4.0f * seat}, 0.0f, 0.0f);
    }
    karts[3].life = LifeState::Wrecked; // a wrecked kart is still in the match
    MatchState m{};
    m.seats[0] = {3, 2, 0, 0};
    m.seats[1] = {5, 1, 0, 0};
    m.seats[2] = {3, 2, 0, 0};
    m.seats[3] = {3, 1, 0, 0};
    m.seats[4] = {9, 0, 0, 0}; // an empty seat's leftovers never show
    m.seats[5] = {0, 0, 0, 0};

    const std::vector<StandingRow> rows = standings(m, karts);
    const std::vector<StandingRow> expected{
        {1, 1, 5, 1}, {3, 2, 3, 1}, {0, 3, 3, 2}, {2, 3, 3, 2}, {5, 5, 0, 0},
    };
    REQUIRE(rows.size() == expected.size());
    for (std::size_t i = 0; i < rows.size(); ++i) {
        INFO("row " << i << ": seat " << int{rows[i].seat} << ", rank " << int{rows[i].rank});
        CHECK(sameRow(rows[i], expected[i]));
    }
}

TEST_CASE("a draw on score and deaths is a shared win; no active seat, no rows")
{
    std::array<KartState, kMaxKarts> karts{};
    for (KartState& k : karts) {
        clearKart(k);
    }
    MatchState m{};
    CHECK(standings(m, karts).empty());

    placeKart(karts[6], HandlingDef{}, {0.0f, 0.6f, 0.0f}, 0.0f, 0.0f);
    placeKart(karts[2], HandlingDef{}, {4.0f, 0.6f, 0.0f}, 0.0f, 0.0f);
    m.seats[6] = {4, 1, 0, 0};
    m.seats[2] = {4, 1, 0, 0};
    const std::vector<StandingRow> rows = standings(m, karts);
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].rank == 1);
    CHECK(rows[1].rank == 1);
}
} // TEST_SUITE("sim/standings")
