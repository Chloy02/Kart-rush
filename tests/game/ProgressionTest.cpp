// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// XP and levels (M6 D22): what a match is worth, and the level a total reaches.
#include "game/save/Progression.hpp"

#include <cstdint>
#include <doctest/doctest.h>
#include <limits>

using kr::game::levelForXp;
using kr::game::MatchResult;
using kr::game::matchXp;

TEST_SUITE("game/progression") {

TEST_CASE("matchXp: 20 for finishing, 10 a kill (20 kills at most), 30 for a win")
{
    CHECK(matchXp({}) == 0);
    CHECK(matchXp({.kills = 0, .finished = true}) == 20);
    CHECK(matchXp({.kills = 4, .finished = true}) == 60);
    CHECK(matchXp({.kills = 4, .finished = true, .won = true}) == 90);
    CHECK(matchXp({.kills = 0, .finished = true, .won = true}) == 50); // a shared first counts as a win
    CHECK(matchXp({.kills = 20, .finished = true, .won = true}) == 250);
    CHECK(matchXp({.kills = 99, .finished = true, .won = true}) == 250);
}

TEST_CASE("levelForXp: level L needs 50 L (L - 1) XP in total, capped at 20")
{
    CHECK(levelForXp(0) == 1);
    CHECK(levelForXp(99) == 1);
    CHECK(levelForXp(100) == 2);
    CHECK(levelForXp(299) == 2);
    CHECK(levelForXp(300) == 3);
    CHECK(levelForXp(std::numeric_limits<uint32_t>::max()) == 20);
}

} // TEST_SUITE("game/progression")
