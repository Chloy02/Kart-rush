// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The levels differ (M4 Task 6; D16): four hard bots (seats 0, 2, 4, 6) against four easy ones (seats 1, 3, 5, 7) in
// one combat match on Proving Grounds, through BotRig, 120 s on each of seeds 1-3. On each seed the hard seats score at
// least as many kills as the easy ones, and over the three, at least 1.5 times as many. The seeds share the spawns and
// differ from the first loot roll on (review minor 8). Under KR_SANITIZE: seed 1 for 30 s, with no ordering check.
#include "bots/BotRig.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/tools/BotHook.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <cstdint>
#include <doctest/doctest.h>
#include <span>
#include <vector>

using namespace kr;
using sim::BotLevel;

namespace {

#ifdef KR_SANITIZE
constexpr bool kSanitized = true;
#else
constexpr bool kSanitized = false;
#endif

constexpr int kSeconds = kSanitized ? 30 : 120;
constexpr uint8_t kAllBots = 0xFF;

struct Kills {
    int hard = 0, easy = 0;
};

// One match: even seats hard, odd seats easy, every seat at its spawn; the credited wrecks by level.
Kills match(uint64_t seed)
{
    const sim::MatchRules rules = test::botCombatRules(kSeconds);
    test::BotRig rig(rules, seed);
    const sim::ArenaDef arena = sim::provingGrounds();
    for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        rig.place(seat, arena.spawns.at(seat).ground, arena.spawns.at(seat).yawRad);
        rig.setDriver(seat,
                      test::makeBot(seat, seat % 2 == 0 ? BotLevel::Hard : BotLevel::Easy, kAllBots, rules, seed));
    }
    Kills k;
    rig.run(kSeconds * sim::kTickHz, [&k](const sim::WorldState&, std::span<const sim::SimEvent> events) {
        for (const sim::SimEvent& e : events) {
            if (e.kind == sim::EventKind::KartWrecked && e.seatB < sim::kMaxKarts) {
                (e.seatB % 2 == 0 ? k.hard : k.easy) += 1;
            }
        }
    });
    return k;
}

} // namespace

TEST_SUITE("bots/difficulty") {
TEST_CASE("four hard bots outscore four easy ones on each of seeds 1-3, and by half again over the three (D16)")
{
    const std::vector<uint64_t> seeds = kSanitized ? std::vector<uint64_t>{1} : std::vector<uint64_t>{1, 2, 3};
    int hard = 0, easy = 0;
    for (const uint64_t seed : seeds) {
        const Kills k = match(seed);
        MESSAGE("seed " << seed << ": hard " << k.hard << " kills, easy " << k.easy << " in " << kSeconds << " s");
        hard += k.hard;
        easy += k.easy;
        CHECK(k.hard + k.easy > 0); // not vacuous: they fought
        if (!kSanitized) {
            CHECK(k.hard >= k.easy);
        }
    }
    MESSAGE("over the seeds: hard " << hard << ", easy " << easy);
    if (!kSanitized) {
        CHECK(2 * hard >= 3 * easy);
    }
}
} // TEST_SUITE("bots/difficulty")
