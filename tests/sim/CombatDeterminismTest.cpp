// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The combat determinism gates (Task 13, ADR-002): a 600-tick combat run of eight scripted karts (all four weapons,
// the loot boxes, wrecks) gives the same world on every tick twice, and its per-tick hashes are pinned by a golden
// recorded on Linux, tracked under Wine (_WIN32) as M1's are; and a rollback with quantisation across a wreck and a
// respawn replays bit for bit. The fixture's input file has DeterminismTest.cpp's format ("KRIN", version 1).
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/Quantization.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/StateCodec.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/tools/HeadlessTools.hpp"
#include "sim/tools/ScriptedDriver.hpp"
#include "sim/world/EntityState.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <doctest/doctest.h>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifndef KR_FIXTURE_DIR
#error "KR_FIXTURE_DIR is set by CMakeLists.txt for kr_tests: the tests/fixtures directory itself"
#endif

using namespace kr::sim;
using kr::test::InputTape;
using kr::test::KartInputs;
using kr::test::provingGroundsWorld;

namespace {

constexpr uint64_t kSeed = 1;
constexpr uint16_t kFirePressEveryTicks = 30;
// The golden is 600 ticks; under the sanitizers every run is 120 ticks and the comparison covers the file's first 120
// lines (the first 120 ticks are the same ticks, whatever the length).
constexpr int kGoldenTicks = 600;
#ifdef KR_SANITIZE
constexpr int kRunTicks = 120;
#else
constexpr int kRunTicks = 600;
#endif

[[nodiscard]] MatchRules combatRules()
{
    MatchRules rules;
    rules.combat = true;
    return rules;
}

[[nodiscard]] std::string fixturePath(const char* name)
{
    return std::string(KR_FIXTURE_DIR) + "/" + name;
}

// What a replay of the combat run saw, tick by tick.
struct CombatReplay {
    std::vector<uint64_t> hashes; // hashWorld after each tick
    std::array<int, static_cast<std::size_t>(EventKind::LootPicked) + 1> eventsOfKind{};
    std::set<WeaponKind> used; // a Stinger firing, a rocket or a mine in the world, a Spike Ring on
    uint32_t dropped = 0;
};

// The tape through advance, from setUpCombatScenario on the open site.
[[nodiscard]] CombatReplay replayCombat(const InputTape& tape)
{
    Simulation simulation(provingGroundsWorld(), HandlingDef{}, kSeed, combatRules());
    kr::test::setUpCombatScenario(simulation, Site::Open);
    CombatReplay r;
    EventBuffer events;
    for (const KartInputs& inputs : tape) {
        events.clear();
        simulation.advance(inputs, events);
        r.hashes.push_back(hashWorld(simulation.state()));
        r.dropped += events.dropped;
        for (const SimEvent& e : events.view()) {
            ++r.eventsOfKind[static_cast<std::size_t>(e.kind)];
        }
        const WorldState& w = simulation.state();
        for (const KartState& k : w.karts) {
            if (stingerFiring(k)) {
                r.used.insert(WeaponKind::Stinger);
            }
            if (spikeActive(k)) {
                r.used.insert(WeaponKind::SpikeRing);
            }
        }
        for (uint32_t i = 0; i < w.entityCount; ++i) {
            if (w.entities[i].kind == EntityKind::Rocket) {
                r.used.insert(WeaponKind::TriRockets);
            } else if (w.entities[i].kind == EntityKind::Mine) {
                r.used.insert(WeaponKind::PocketMines);
            }
        }
    }
    return r;
}

[[nodiscard]] int count(const CombatReplay& r, EventKind kind)
{
    return r.eventsOfKind[static_cast<std::size_t>(kind)];
}

// ---- the golden fixture: DeterminismTest.cpp's format -----------------------------------------------------------

constexpr std::array<char, 4> kInputsMagic{'K', 'R', 'I', 'N'};
constexpr std::size_t kInputsHeaderBytes = 12;

void writeFixtures(const InputTape& tape, const std::vector<uint64_t>& hashes)
{
    std::string bytes(kInputsMagic.begin(), kInputsMagic.end());
    const auto put = [&bytes](uint32_t value, int size) {
        for (int i = 0; i < size; ++i) {
            bytes.push_back(static_cast<char>((value >> (8 * i)) & 0xFFu));
        }
    };
    put(1, 2); // the version
    put(kMaxKarts, 2);
    put(static_cast<uint32_t>(tape.size()), 4);
    for (const KartInputs& inputs : tape) {
        for (const InputCmd& c : inputs) {
            bytes += {static_cast<char>(c.steer), static_cast<char>(c.throttle), static_cast<char>(c.buttons),
                      static_cast<char>(c.charge)};
        }
    }
    std::ofstream in(fixturePath("sim-combat-600.inputs"), std::ios::binary | std::ios::trunc);
    in.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    std::ofstream lines(fixturePath("sim-combat-600.hashes"), std::ios::trunc);
    for (const uint64_t hash : hashes) {
        std::array<char, 17> text{};
        const auto end = std::to_chars(text.data(), text.data() + 16, hash, 16).ptr;
        lines << std::string(static_cast<std::size_t>(16 - (end - text.data())), '0') << std::string(text.data(), end)
              << '\n';
    }
    REQUIRE(in.good());
    REQUIRE(lines.good());
}

[[nodiscard]] InputTape readInputs()
{
    std::ifstream in(fixturePath("sim-combat-600.inputs"), std::ios::binary);
    REQUIRE_MESSAGE(in.is_open(), "cannot open the golden fixture sim-combat-600.inputs");
    const std::vector<uint8_t> b((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto get = [&b](std::size_t at, int size) {
        uint32_t value = 0;
        for (int i = 0; i < size; ++i) {
            value |= static_cast<uint32_t>(b[at + static_cast<std::size_t>(i)]) << (8 * i);
        }
        return value;
    };
    REQUIRE(b.size() >= kInputsHeaderBytes);
    REQUIRE(std::equal(kInputsMagic.begin(), kInputsMagic.end(), b.begin()));
    REQUIRE(get(4, 2) == 1);
    REQUIRE(get(6, 2) == static_cast<uint32_t>(kMaxKarts));
    REQUIRE(get(8, 4) == static_cast<uint32_t>(kGoldenTicks));
    REQUIRE(b.size() == kInputsHeaderBytes + std::size_t{kGoldenTicks} * kMaxKarts * sizeof(InputCmd));
    InputTape tape(kGoldenTicks);
    std::size_t at = kInputsHeaderBytes;
    for (KartInputs& inputs : tape) {
        for (InputCmd& c : inputs) {
            c = {static_cast<int8_t>(b[at]), static_cast<int8_t>(b[at + 1]), b[at + 2], b[at + 3]};
            at += sizeof(InputCmd);
        }
    }
    return tape;
}

[[nodiscard]] std::vector<uint64_t> readHashes()
{
    std::ifstream in(fixturePath("sim-combat-600.hashes"));
    REQUIRE_MESSAGE(in.is_open(), "cannot open the golden fixture sim-combat-600.hashes");
    std::vector<uint64_t> hashes;
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        uint64_t value = 0;
        const auto [stop, error] = std::from_chars(line.data(), line.data() + line.size(), value, 16);
        REQUIRE_MESSAGE((line.size() == 16 && error == std::errc{} && stop == line.data() + line.size()),
                        "malformed line in sim-combat-600.hashes: '" << line << "'");
        hashes.push_back(value);
    }
    return hashes;
}

// The tick of the first difference between two hash lists, or -1 when they are the same list.
[[nodiscard]] int firstDifference(const std::vector<uint64_t>& a, const std::vector<uint64_t>& b)
{
    const auto [ia, ib] = std::mismatch(a.begin(), a.end(), b.begin(), b.end());
    return ia == a.end() && ib == b.end() ? -1 : static_cast<int>(ia - a.begin());
}

} // namespace

TEST_SUITE("sim/combat-gates") {
TEST_CASE("the combat run twice gives the same world on every tick, with all four weapons, boxes and wrecks")
{
    const MatchRules rules = combatRules();
    const auto first = kr::test::driveMixedScenario(Site::Open, kRunTicks, kFirePressEveryTicks, kSeed, rules,
                                                    kr::test::setUpCombatScenario);
    const auto second = kr::test::driveMixedScenario(Site::Open, kRunTicks, kFirePressEveryTicks, kSeed, rules,
                                                     kr::test::setUpCombatScenario);
    REQUIRE(first.hashes.size() == static_cast<std::size_t>(kRunTicks));
    CHECK(first.tape == second.tape);
    CHECK(firstDifference(first.hashes, second.hashes) == -1);
    CHECK(first.everySortedAndStamped);
    CHECK(first.dropped == 0);
    CHECK(std::set<uint64_t>(first.hashes.begin(), first.hashes.end()).size() == first.hashes.size());

    // The run is a combat run: the replay of its tape is the same run, and it used everything.
    const CombatReplay replay = replayCombat(first.tape);
    CHECK(firstDifference(replay.hashes, first.hashes) == -1);
    CHECK(replay.used.size() == 4);
    CHECK(count(replay, EventKind::EntitySpawned) > 0);
    MESSAGE(kRunTicks << " combat ticks: " << count(replay, EventKind::KartWrecked) << " wrecks, "
                      << count(replay, EventKind::LootPicked) << " pickups, " << count(replay, EventKind::EntitySpawned)
                      << " spawns, " << count(replay, EventKind::KartBump) << " bumps");
    if (kRunTicks == kGoldenTicks) {
        CHECK(count(replay, EventKind::KartWrecked) > 0);
        CHECK(count(replay, EventKind::LootPicked) > 0);
    }
}

TEST_CASE(
    "golden per-tick hashes: the recorded combat inputs reproduce the Linux-generated hashes (tracked under Wine)")
{
    // KR_WRITE_FIXTURES=1 regenerates both files from a live run of the scripted drivers, which is allowed only in the
    // task that owns them or for a deliberate arithmetic change (ADR-002). The comparison below then reads them back.
    const char* const write = std::getenv("KR_WRITE_FIXTURES");
    if (write != nullptr && std::string(write) == "1") {
        const auto recorded = kr::test::driveMixedScenario(Site::Open, kGoldenTicks, kFirePressEveryTicks, kSeed,
                                                           combatRules(), kr::test::setUpCombatScenario);
        writeFixtures(recorded.tape, recorded.hashes);
    }
    InputTape tape = readInputs();
    const std::vector<uint64_t> golden = readHashes();
    REQUIRE(golden.size() == static_cast<std::size_t>(kGoldenTicks));
    tape.resize(static_cast<std::size_t>(kRunTicks));
    const CombatReplay replay = replayCombat(tape);
    const std::vector<uint64_t> expected(golden.begin(), golden.begin() + kRunTicks);
    const int mismatch = firstDifference(replay.hashes, expected);
    INFO("the golden is the hash after each tick, so line N is the world at the start of tick N + 1");
#ifdef _WIN32
    // Tracked, not gated (ADR-002; review minor 6): Windows under Wine reports a difference from the Linux hashes.
    WARN_MESSAGE(mismatch == -1, "TRACKED linux-vs-wine combat hash: first mismatch at tick " << mismatch);
#else
    CHECK_MESSAGE(mismatch == -1, "first mismatch at tick " << mismatch);
#endif
}

TEST_CASE("rollback with quantisation across a wreck and a respawn: save, N ticks, restore, N ticks, bit-identical")
{
    // Seat 0's Spike Ring touches seat 1 (a wreck on tick 0, a respawn on tick 180); seat 2's Stinger fires at seat 3
    // 8 m ahead; seat 4 takes box 0. Snapshots at tick 0, before it all, and at tick 100, with seat 1 wrecked.
    Simulation sim(provingGroundsWorld(), HandlingDef{}, kSeed, combatRules());
    const HandlingDef& h = sim.handling();
    const float ride = rideHeight(h);
    WorldState& w = sim.state();
    placeKart(w.karts[0], h, {proving::kOpenX, ride, -20.0f}, 0.0f, 0.0f);
    placeKart(w.karts[1], h, {proving::kOpenX + 0.85f, ride, -20.0f}, 0.0f, 0.0f);
    placeKart(w.karts[2], h, {proving::kOpenX + 20.0f, ride, 0.0f}, 0.0f, 0.0f);
    placeKart(w.karts[3], h, {proving::kOpenX + 20.0f, ride, 8.0f}, 0.0f, 0.0f);
    placeKart(w.karts[4], h, provingGrounds().lootPoints[0] + kr::core::Vec3{0.0f, ride, 0.0f}, 0.0f, 0.0f);
    w.karts[0].weapon = static_cast<uint8_t>(WeaponKind::SpikeRing);
    w.karts[0].weaponCooldown = 300;
    w.karts[2].weapon = static_cast<uint8_t>(WeaponKind::Stinger);
    w.karts[2].ammo = kStingerRounds;

    constexpr int kTicks = 240;
    InputTape tape(kTicks);
    tape[0][2] = {0, 0, kFireHeld | kFirePressed, 0};
    for (std::size_t t = 1; t < tape.size(); ++t) {
        tape[t][0].throttle = tape[t][3].throttle = 60; // something to predict
        tape[t][0].steer = 40;
    }
    std::vector<QuantizedWorld> saved;
    std::vector<uint64_t> hashes;
    bool sawWreck = false;
    EventBuffer events;
    for (int t = 0; t < kTicks; ++t) {
        if (t == 0 || t == 100) {
            saved.push_back(sim.quantizeNow());
        }
        events.clear();
        sim.advance(tape[static_cast<std::size_t>(t)], events);
        hashes.push_back(hashWorld(sim.state()));
        sawWreck = sawWreck || sim.state().karts[1].life == LifeState::Wrecked;
    }
    REQUIRE(sawWreck);
    CHECK(sim.state().karts[1].life == LifeState::Driving); // respawned by tick 181
    CHECK(sim.state().karts[3].health < kMaxHealth);
    CHECK(sim.state().karts[4].weapon != 0);

    for (const QuantizedWorld& q : saved) {
        CAPTURE(q.tick);
        sim.restore(q);
        std::vector<uint64_t> again;
        for (auto t = static_cast<int>(q.tick); t < kTicks; ++t) {
            events.clear();
            sim.advance(tape[static_cast<std::size_t>(t)], events);
            again.push_back(hashWorld(sim.state()));
        }
        CHECK(firstDifference(again, std::vector<uint64_t>(hashes.begin() + static_cast<std::ptrdiff_t>(q.tick),
                                                           hashes.end())) == -1);
    }
}

TEST_CASE("--bench-sim's combat row: --combat runs it alone, and it has no deck or stress variant")
{
    const auto bench = [](std::initializer_list<std::string_view> args) {
        const std::vector<std::string_view> list(args);
        return runSimBench(list);
    };
    CHECK(bench({"--smoke", "--combat"}) == 0);
    CHECK(bench({"--smoke", "--combat", "--site", "deck"}) == 2);
    CHECK(bench({"--smoke", "--combat", "--stress"}) == 2);
}
} // TEST_SUITE("sim/combat-gates")
