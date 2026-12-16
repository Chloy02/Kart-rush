// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Bots on the new arenas (M6 Task 9, D11): eight normal bots, 30 s with combat, through BotRig on Lava Isle and on Sky
// Docks, each on its arena's shared graph, where the lava, the void, the pads and the teleporters are holes. Task 9's
// floor: at most one environment death per bot seat, and every bot gets about. M6 FX1 (the drive keeps off lethal
// ground) gates D15's environment-death budget, at most 1 summed over the bot seats, on 60 s runs of seeds 1-3; the
// longest stuck and loiter runs are reported against D15's 5 s and 15 s, which the soak proper (Task 16) gates.
#include "bots/BotRig.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/tools/BotHook.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/Arenas.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <span>
#include <string>

using namespace kr;
using core::Vec3;

namespace {

constexpr int kSeconds = 30;
constexpr float kStuckRadius = 5.0f,
                kLoiterRadius = 12.0f; // m: D15's rules (net's kBotStuckRadiusM, kBotLoiterRadiusM)

float planar(Vec3 a, Vec3 b)
{
    return std::hypot(a.x - b.x, a.z - b.z);
}

struct Figures {
    std::array<int, sim::kMaxKarts> envDeaths{}, kills{}, pickups{};
    std::array<int, sim::kMaxKarts> longestStuck{};  // ticks: Driving ticks within kStuckRadius of the run's start
    std::array<int, sim::kMaxKarts> longestLoiter{}; // the same within kLoiterRadius
    std::array<float, sim::kMaxKarts> driven{};      // m on the ground plane, while Driving
};

// Eight normal bots from the arena's spawns, combat on, for `seconds` of the match seeded `seed`.
Figures runBots(const sim::ArenaDef& arena, int seconds = kSeconds, uint64_t seed = 1)
{
    const sim::MatchRules rules = test::botCombatRules(seconds);
    test::BotRig rig(arena, rules, seed);
    for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        rig.place(seat, arena.spawns[seat].ground, arena.spawns[seat].yawRad);
        rig.setDriver(seat, test::makeBot(seat, sim::BotLevel::Normal, 0xFF, rules, seed, arena));
    }
    Figures f;
    std::array<Vec3, sim::kMaxKarts> last{}, start{}, loiterStart{};
    std::array<int, sim::kMaxKarts> run{}, loiter{};
    for (std::size_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        last[seat] = start[seat] = rig.state().karts[seat].position;
    }
    rig.run(seconds * sim::kTickHz, [&](const sim::WorldState& w, std::span<const sim::SimEvent> events) {
        for (const sim::SimEvent& e : events) {
            if (e.seatA >= sim::kMaxKarts) {
                continue;
            }
            if (e.kind == sim::EventKind::KartWrecked) {
                if (e.seatB < sim::kMaxKarts) {
                    ++f.kills[e.seatB];
                } else if (e.reserved == static_cast<uint8_t>(sim::DamageCause::Void)) {
                    ++f.envDeaths[e.seatA]; // D15's environment death: an uncredited fall, lava included (D4)
                }
            } else if (e.kind == sim::EventKind::LootPicked) {
                ++f.pickups[e.seatA];
            }
        }
        for (std::size_t seat = 0; seat < sim::kMaxKarts; ++seat) {
            const sim::KartState& k = w.karts[seat];
            const bool driving = k.life == sim::LifeState::Driving;
            const float step = planar(k.position, last[seat]);
            if (driving && step < 2.0f) { // a respawn's jump is not driving
                f.driven[seat] += step;
            }
            if (!driving || w.tick >= rules.matchTicks) { // MatchHarness counts no tick of a match that is over
                run[seat] = loiter[seat] = 0;
            } else {
                if (run[seat] == 0 || planar(k.position, start[seat]) > kStuckRadius) {
                    start[seat] = k.position;
                    run[seat] = 0;
                }
                if (loiter[seat] == 0 || planar(k.position, loiterStart[seat]) > kLoiterRadius) {
                    loiterStart[seat] = k.position;
                    loiter[seat] = 0;
                }
                f.longestStuck[seat] = std::max(f.longestStuck[seat], ++run[seat]);
                f.longestLoiter[seat] = std::max(f.longestLoiter[seat], ++loiter[seat]);
            }
            last[seat] = k.position;
        }
    });
    return f;
}

// D11's run: at most 1 environment death per bot seat, and every bot drives at least 50 m. The rest is reported.
void checkRun(const std::string& title, const sim::ArenaDef& arena)
{
    const Figures f = runBots(arena);
    int kills = 0, envDeaths = 0, pickups = 0, stuck = 0;
    float least = f.driven[0];
    for (std::size_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        CHECK_MESSAGE(f.envDeaths[seat] <= 1, title, ": seat ", seat, " fell or burned ", f.envDeaths[seat], " times");
        CHECK_MESSAGE(f.driven[seat] >= 50.0f, title, ": seat ", seat, " drove only ", f.driven[seat], " m");
        kills += f.kills[seat];
        envDeaths += f.envDeaths[seat];
        pickups += f.pickups[seat];
        stuck = std::max(stuck, f.longestStuck[seat]);
        least = std::min(least, f.driven[seat]);
    }
    MESSAGE(title, ", ", kSeconds, " s, 8 normal bots: ", kills, " kills, ", envDeaths, " environment deaths, ",
            pickups, " pickups, the longest stuck run ", static_cast<float>(stuck) / sim::kTickHz,
            " s, the least driven ", least, " m");
}

// FX1's gate: 60 s of each of seeds 1-3, each with at most 1 environment death summed over the bot seats (D15's
// kBotEnvDeathsGate). Stuck and loiter are reported.
void checkBudget(const std::string& title, const sim::ArenaDef& arena)
{
    constexpr int kBudgetSeconds = 60;
    for (uint64_t seed = 1; seed <= 3; ++seed) {
        const Figures f = runBots(arena, kBudgetSeconds, seed);
        int kills = 0, envDeaths = 0, pickups = 0, stuck = 0, loiter = 0, fewest = f.pickups[0];
        for (std::size_t seat = 0; seat < sim::kMaxKarts; ++seat) {
            kills += f.kills[seat];
            envDeaths += f.envDeaths[seat];
            pickups += f.pickups[seat];
            fewest = std::min(fewest, f.pickups[seat]);
            stuck = std::max(stuck, f.longestStuck[seat]);
            loiter = std::max(loiter, f.longestLoiter[seat]);
        }
        CHECK_MESSAGE(envDeaths <= 1, title, " seed ", seed, ": ", envDeaths, " environment deaths");
        MESSAGE(title, " seed ", seed, ", ", kBudgetSeconds, " s: ", envDeaths,
                " environment deaths, the longest stuck ", static_cast<float>(stuck) / sim::kTickHz,
                " s (D15: 5), loiter ", static_cast<float>(loiter) / sim::kTickHz, " s (15), ", kills, " kills, ",
                pickups, " pickups (fewest ", fewest, ")");
    }
}

} // namespace

TEST_SUITE("bots/arena-bots") {
TEST_CASE("eight normal bots on Lava Isle, 60 s of seeds 1-3: at most 1 environment death a run (FX1, D15)")
{
    checkBudget("Lava Isle", sim::lavaIsle());
}

TEST_CASE("eight normal bots on Sky Docks, 60 s of seeds 1-3: at most 1 environment death a run (FX1, D15)")
{
    checkBudget("Sky Docks", sim::skyDocks());
}

TEST_CASE("eight normal bots on Lava Isle for 30 s with combat: at most 1 environment death each, each drives 50 m")
{
    checkRun("Lava Isle", sim::lavaIsle());
}

TEST_CASE("eight normal bots on Sky Docks for 30 s with combat: at most 1 environment death each, each drives 50 m")
{
    checkRun("Sky Docks", sim::skyDocks());
}
} // TEST_SUITE("bots/arena-bots")
