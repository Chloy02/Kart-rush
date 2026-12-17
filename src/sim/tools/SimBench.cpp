// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// kartrush --bench-sim (Task 23): the cost of one simulation tick and of a 19-tick correction, timed with spike S1's
// method (spikes/s1/src/bench.cpp) on S1's mixed scenario (MixedScenario.hpp), eight karts under the scripted drivers
// with fire off. For each configuration: 600 warm-up ticks, then 6,000 timed advance calls (the quantisation of the
// even ticks included, as both the server and the client run them), then 400 timed replays (restore plus 19 ticks),
// as JSON in S1's shape. ADR-003 budgets the step at 100 us typical (8 karts, 20 entities) and 150 us at the entity
// cap, and ADR-004 the replay at 3,000 us; scripts/bench-sim.sh gates the median of three runs against them. The
// timings are valid only on a quiet machine, pinned to one core.
//
// Usage: --bench-sim [--site open|deck] [--entities 20|64] [--stress] [--combat] [--weapons] [--bots] [--ticks N]
//        [--replays N] [--smoke] [--phases] [--arena NAME]
// With no selection it runs all seven rows: open/20, deck/20, open/64, deck/64, deck/64-stress (S1's 64 bouncers past
// the caps, reported only), open/combat (M3, reported only: the eight karts in a combat match that never ends, taking
// boxes and tapping fire every 15 ticks, with the Stinger's line-of-sight casts), and open/64-weapons (M7 Task 4: the
// entity cap with v1's own weapons, spawnWeaponsLoad below, in a v1 combat match with fire off, gated as the other cap
// rows; --weapons selects it alone); and, when the caller gives a BotFactory (the kartrush binary always does), an
// eighth, open/bots7 (M4 D17: open/combat's scene with seat 0
// scripted and seats 1-7 normal bots, the seven thinks of each timed tick summed and timed apart from the step, as
// think_p50_us, think_p95_us and think_p99_us; scripts/bench-sim.sh gates the p95 at 100 us, and, so that idle bots
// cannot pass it, bots_active, the share of the bots' timed inputs that are not neutral, at 0.5). --site and --entities
// select among the first four, --stress selects the stress row alone, --combat the combat row alone and --bots the bots
// row alone (a usage error with no factory). --smoke runs 30 ticks and 3 replays with the timings suppressed; --phases
// adds each phase's share, which needs a build with the CMake option KR_SIM_PHASE_TIMERS. --arena NAME (M6 Task 16:
// proving-grounds, lava-isle or sky-docks) runs the bots row on that arena, its karts starting at the arena's spawns
// (on Proving Grounds, as before, on the open site), and the row's JSON names it in "arena"; reported, never gated.
// Every other row is a scene of Proving Grounds', so another arena needs --bots.
//
// Exit status: 0 when every row ran and every row but the stress, combat and bots ones ended with all its entities
// live, 1 when one did not, 2 for a usage error (nothing runs).
#include "core/FpEnv.hpp"
#include "core/Log.hpp"
#include "core/Version.hpp"
#include "sim/Events.hpp"
#include "sim/Quantization.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/Step.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/match/MatchPhases.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/tools/HeadlessTools.hpp"
#include "sim/tools/MixedScenario.hpp"
#include "sim/tools/ScriptedDriver.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/Arenas.hpp"
#include "sim/world/EntityState.hpp"
#include "sim/world/EntityStore.hpp"
#include "sim/world/PhysicsWorld.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace kr::sim {

#ifdef KR_SIM_PHASE_TIMERS
// Defined in Step.cpp, with no header, because only a profiling build has it: the wall-clock time of each part of this
// thread's latest stepWorld, in nanoseconds, in the order of kPhaseNames below. The extent is part of the mangled
// name, so a list that grew on one side only would not link.
void copyLastStepPhaseNanos(std::span<int64_t, 7> out);
#endif

namespace {

using Clock = std::chrono::steady_clock;

// S1's method.
constexpr int kWarmupTicks = 600, kTimedTicks = 6000, kTimedReplays = 400;
constexpr int kSmokeWarmupTicks = 4, kSmokeTicks = 30, kSmokeReplays = 3;
constexpr int kReplayTicks = 19;        // a correction at 150 ms of RTT plus the input lead (ADR-004)
constexpr int kTicksBetweenReplays = 7; // S1's: the world moves on between two corrections
constexpr int kMaxCount = 1000000;      // --ticks and --replays

// The budgets, printed with the results; scripts/bench-sim.sh gates the medians against them.
constexpr int kStepTypicalBudgetUs = 100, kStepWorstBudgetUs = 150, kReplayBudgetUs = 3000;

struct Row {
    std::string_view name;
    Site site;
    int entities;
    bool stress, combat = false, bots = false, weapons = false;
};

// The four gated rows, the stress row, the combat row, the weapons row and the bots row. The M1 64 rows are the cap
// case: 32 bouncers, 24 mines and 8 turrets (Task 15). The combat and bots rows have no M1 test entities: their rockets
// and mines are the karts' own. The weapons row is the cap case again, with v1's entities (spawnWeaponsLoad). The bots
// row is the combat row's scene with seats 1-7 bots (and runs only with a factory); it stays last.
constexpr std::array<Row, 8> kRows{{
    {"open/20", Site::Open, 20, false},
    {"deck/20", Site::Deck, 20, false},
    {"open/64", Site::Open, 64, false},
    {"deck/64", Site::Deck, 64, false},
    {"deck/64-stress", Site::Deck, 64, true},
    {"open/combat", Site::Open, 0, false, true},
    {"open/64-weapons", Site::Open, 64, false, false, false, true},
    {"open/bots7", Site::Open, 0, false, false, true},
}};
// The bots row's bots: seats 1-7, at the default level (D17).
constexpr uint8_t kBenchBotMask = 0xFE;
// The combat row's fire cadence: the sustained bandwidth gate's (kGatedFireCadenceTicks, which is net's).
constexpr uint16_t kCombatFireEveryTicks = 15;
// The weapons row's Boomer shells: released after 30 ticks held, so lobbed 19 m.
constexpr uint8_t kWeaponsShellCharge = 30;

#ifdef KR_SIM_PHASE_TIMERS
// Step.cpp's parts, in the order of its enum Part: phases 1-2, 3, 4, 5 and 6, the events' sort, and the whole of
// stepWorld. The link checks only how many there are, so a reordering of Part must reorder this list too.
constexpr std::array<std::string_view, 7> kPhaseNames{"drive",  "sweep", "contacts", "entities",
                                                      "timers", "sort",  "step"};
#endif

struct Options {
    std::optional<Site> site;
    std::optional<int> entities;
    bool stress = false, combat = false, bots = false, weapons = false;
    std::optional<int> ticks, replays;
    bool smoke = false;
    bool phases = false;
    ArenaId arena = ArenaId::ProvingGrounds; // M6 Task 16: the bots row's
};

[[nodiscard]] bool usageError(const char* what, std::string_view arg)
{
    KR_LOG_ERROR("--bench-sim: %s '%.*s' (usage: --bench-sim [--site open|deck] [--entities 20|64] [--stress] "
                 "[--combat] [--weapons] [--bots] [--ticks N] [--replays N] [--smoke] [--phases] [--arena NAME])",
                 what, static_cast<int>(arg.size()), arg.data());
    return false;
}

// A count from 1 to kMaxCount, all of the text a number.
[[nodiscard]] std::optional<int> parseCount(std::string_view text)
{
    int value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || value < 1 || value > kMaxCount) {
        return std::nullopt;
    }
    return value;
}

[[nodiscard]] bool parse(std::span<const std::string_view> args, Options& o)
{
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        const bool takesValue =
            arg == "--site" || arg == "--entities" || arg == "--ticks" || arg == "--replays" || arg == "--arena";
        if (takesValue && i + 1 == args.size()) {
            return usageError("a value is missing after", arg);
        }
        if (arg == "--smoke") {
            o.smoke = true;
        } else if (arg == "--stress") {
            o.stress = true;
        } else if (arg == "--combat") {
            o.combat = true;
        } else if (arg == "--bots") {
            o.bots = true;
        } else if (arg == "--weapons") {
            o.weapons = true;
        } else if (arg == "--phases") {
            o.phases = true;
        } else if (arg == "--site") {
            const std::string_view value = args[++i];
            if (value != "open" && value != "deck") {
                return usageError("--site is open or deck, not", value);
            }
            o.site = value == "open" ? Site::Open : Site::Deck;
        } else if (arg == "--entities") {
            const std::string_view value = args[++i];
            if (value != "20" && value != "64") {
                return usageError("--entities is 20 or 64, not", value);
            }
            o.entities = value == "20" ? 20 : 64;
        } else if (arg == "--arena") {
            const std::optional<ArenaId> id = parseArenaName(args[++i]);
            if (!id) {
                return usageError("--arena is proving-grounds, lava-isle, sky-docks or lock-yard, not", args[i]);
            }
            o.arena = *id;
        } else if (arg == "--ticks" || arg == "--replays") {
            const std::optional<int> count = parseCount(args[++i]);
            if (!count) {
                return usageError("a count from 1 to 1000000 is needed, not", args[i]);
            }
            (arg == "--ticks" ? o.ticks : o.replays) = count;
        } else {
            return usageError("unknown argument", arg);
        }
    }
    if (o.arena != ArenaId::ProvingGrounds && !o.bots) {
        return usageError("only the bots row runs on another arena than Proving Grounds: add --bots to", "--arena");
    }
#ifndef KR_SIM_PHASE_TIMERS
    if (o.phases) {
        return usageError("this build has no phase timers (configure with -DKR_SIM_PHASE_TIMERS=ON) for", "--phases");
    }
#endif
    return true;
}

// The rows the options select: with --stress the stress row, with --combat the combat row, with --weapons the weapons
// row, with --bots the bots row, with --site or --entities the M1 gated rows that match, and with no selection all
// seven, plus the bots row given bots.
[[nodiscard]] std::vector<Row> selectRows(const Options& o, bool haveBots)
{
    const bool anySelection = o.stress || o.combat || o.bots || o.weapons || o.site || o.entities;
    std::vector<Row> rows;
    for (const Row& row : kRows) {
        const bool kindMatches = !anySelection || (row.stress == o.stress && row.combat == o.combat &&
                                                   row.bots == o.bots && row.weapons == o.weapons);
        if (row.bots && !haveBots) {
            continue;
        }
        if (kindMatches && (!o.site || row.site == *o.site) && (!o.entities || row.entities == *o.entities)) {
            rows.push_back(row);
        }
    }
    return rows;
}

struct Stats {
    double mean = 0, p50 = 0, p95 = 0, p99 = 0, max = 0;
};

// S1's summarise: the percentile p is the sorted sample at index p * n, the last one at most.
[[nodiscard]] Stats summarise(std::vector<double> v)
{
    Stats s;
    if (v.empty()) {
        return s;
    }
    std::sort(v.begin(), v.end());
    double sum = 0;
    for (const double x : v) {
        sum += x;
    }
    const auto percentile = [&v](double p) {
        return v[std::min(static_cast<std::size_t>(p * static_cast<double>(v.size())), v.size() - 1)];
    };
    s.mean = sum / static_cast<double>(v.size());
    s.p50 = percentile(0.50);
    s.p95 = percentile(0.95);
    s.p99 = percentile(0.99);
    s.max = v.back();
    return s;
}

[[nodiscard]] double microseconds(Clock::duration d)
{
    return std::chrono::duration<double, std::micro>(d).count();
}

// R13 (2026-11-09): the kill height (Tasks 13 and 16) despawns the bouncers that fall through the holes in the proving
// grounds, and without a refill a cap row would end with only its 32 mines and turrets live, timing a scene that
// thinned out as it ran. So before every advance the bench makes outside a timed replay, and so never inside a timed
// region, each bouncer of the scenario that is gone is put back as Task 15 spawned it: the same state and id, at its
// place in the id-sorted array. That keeps the array canonical and every owner within its caps (the owner had the
// bouncer before), and serves the stress row too, whose bouncers are past the caps, so that the entity store, which
// would evict for them, cannot take them. Bench-only, and slightly heavier than S1's bench, whose fallen bouncers
// stayed live but touched nothing. M7 Task 4: the weapons row refills every entity of its load the same way, so a
// projectile that hit or a mine that went off is fired or dropped again as at the start.
class BouncerRefill {
  public:
    // Remembers the bouncers of a world that setupMixedScenario has just filled, or with `everyEntity` all its
    // entities.
    explicit BouncerRefill(const WorldState& w, bool everyEntity = false)
    {
        for (std::size_t i = 0; i < w.entityCount; ++i) {
            if (everyEntity || w.entities[i].kind == EntityKind::TestBouncer) {
                bouncers_.push_back(w.entities[i]);
            }
        }
    }

    // Puts back every remembered bouncer that is no longer live, and counts it.
    void apply(WorldState& w)
    {
        for (const EntityState& bouncer : bouncers_) {
            if (findEntity(w, EntityId{bouncer.id}) != nullptr || w.entityCount >= kMaxEntities) {
                continue;
            }
            std::size_t at = w.entityCount;
            while (at > 0 && w.entities[at - 1].id > bouncer.id) {
                w.entities[at] = w.entities[at - 1];
                --at;
            }
            w.entities[at] = bouncer;
            ++w.entityCount;
            ++refills_;
        }
        // The canonical array the refill promises: live entities in id order (findEntity's binary search needs it).
        assert(std::is_sorted(w.entities.begin(), w.entities.begin() + w.entityCount,
                              [](const EntityState& a, const EntityState& b) { return a.id < b.id; }));
    }

    [[nodiscard]] int refills() const { return refills_; }

  private:
    std::vector<EntityState> bouncers_;
    int refills_ = 0;
};

struct RowResult {
    Row row;
    int ticks = 0, replays = 0;
    uint32_t liveEntitiesEnd = 0;
    int refills = 0;
    Stats step, replay, think; // think: the bots row's seven thinks per timed tick, summed
    double botsActive = 0;     // the bots row: the share of the bots' timed inputs that are not neutral (review M2)
    std::vector<Stats> phases; // with --phases: kPhaseNames, then the rest of advance (the quantisation)
};

using SeatInputs = std::array<InputCmd, kMaxKarts>;

// The weapons row's load (M7 Task 4, spec 9.2's "at the entity cap"): every seat at every per-owner cap with v1's own
// entities, spawned as their weapons spawn them: two Tri-Rockets, a Boomer shell and a frost shot arming on the muzzle
// (4 projectiles), three Pocket Mines dropped behind the kart (3 traps) and a Sentry (1 deployable), so 64 in all.
void spawnWeaponsLoad(WorldState& w)
{
    const core::ScopedSimFpState fpState;
    EventBuffer discarded;
    for (uint8_t seat = 0; seat < kMaxKarts; ++seat) {
        fireRocket(w, seat, discarded);
        fireRocket(w, seat, discarded);
        fireShell(w, seat, kWeaponsShellCharge, discarded);
        fireFrost(w, seat, discarded);
        for (int mine = 0; mine < kMaxTrapsPerOwner; ++mine) {
            dropMine(w, seat, discarded);
        }
        deploySentry(w, seat, discarded);
    }
    assert(w.entityCount == kMaxEntities);
}

// One row on a Simulation of its own, on the shared world (built from `arena`).
[[nodiscard]] RowResult runRow(const std::shared_ptr<const PhysicsWorld>& world, const ArenaDef& arena, const Row& row,
                               int warmupTicks, int ticks, int replays, bool phases, const BotFactory& bots)
{
    const HandlingDef handling;
    MatchRules rules = row.weapons ? v1MatchRules() : MatchRules{};
    rules.combat = row.combat || row.bots || row.weapons;
    rules.matchTicks = std::numeric_limits<uint32_t>::max(); // a combat match that outlasts the bench
    Simulation simulation(world, handling, 1, rules);
    MixedScenarioOptions scenario;
    scenario.site = row.site;
    scenario.entities = row.weapons ? 0 : row.entities; // the weapons row: karts only, then its own load
    scenario.bypassCaps = row.stress;
    setupMixedScenario(simulation.state(), handling, scenario);
    if (row.weapons) {
        spawnWeaponsLoad(simulation.state());
    }
    // M6 Task 16: on another arena (the bots row only) the open site is not there, so the karts start at its spawns.
    if (arena.name != arenaName(ArenaId::ProvingGrounds)) {
        for (uint8_t seat = 0; seat < kMaxKarts; ++seat) {
            placeAtSpawn(simulation.state().karts[seat], handling, arena.spawns[seat]);
        }
    }
    BouncerRefill refill(simulation.state(), row.weapons);

    // Fire stays off but in the combat and bots rows: a rocket would evict the scenario's bouncers (or the weapons
    // row's load) from their owners' caps. In the bots row, seats 1-7 are the factory's, made here before the first
    // tick.
    std::vector<SeatDriver> drivers;
    drivers.reserve(kMaxKarts);
    for (uint8_t seat = 0; seat < kMaxKarts; ++seat) {
        if (row.bots && ((kBenchBotMask >> seat) & 1u) != 0) {
            drivers.push_back(bots({.arena = &arena,
                                    .handling = handling,
                                    .rules = rules,
                                    .matchSeed = 1, // the Simulation's
                                    .seat = seat,
                                    .botMask = kBenchBotMask,
                                    .level = BotLevel::Normal}));
        } else {
            drivers.push_back(
                [driver = mixedDriverFor(seat, row.site, row.combat || row.bots ? kCombatFireEveryTicks : 0)](
                    const WorldState& w, uint8_t s, Tick planTick) mutable { return driver.think(w, s, planTick); });
        }
    }
    EventBuffer events;
    SeatInputs inputs{};
    // Every seat's input for planTick. In the bots row, one span times the seven bots, seats 1-7, into `botTimes`.
    const uint8_t firstBot = row.bots ? 1 : kMaxKarts;
    int botInputs = 0, activeBotInputs = 0; // timed ticks only: an idle brain would pass the think gate (review M2)
    const auto think = [&](SeatInputs& out, Tick planTick, std::vector<double>* botTimes = nullptr) {
        Clock::time_point start;
        for (uint8_t seat = 0; seat < kMaxKarts; ++seat) {
            if (seat == firstBot) {
                start = Clock::now();
            }
            out[seat] = drivers[seat](simulation.state(), seat, planTick);
        }
        if (botTimes != nullptr && row.bots) {
            botTimes->push_back(microseconds(Clock::now() - start));
            for (uint8_t seat = firstBot; seat < kMaxKarts; ++seat) {
                ++botInputs;
                activeBotInputs += out[seat] == InputCmd{} ? 0 : 1;
            }
        }
    };
    const auto untimedAdvance = [&] {
        refill.apply(simulation.state());
        think(inputs, simulation.state().tick);
        events.clear();
        simulation.advance(inputs, events);
    };

    for (int t = 0; t < warmupTicks; ++t) {
        untimedAdvance();
    }

    RowResult result;
    result.row = row;
    result.ticks = ticks;
    result.replays = replays;
    std::vector<double> step, thinkTimes;
    step.reserve(static_cast<std::size_t>(ticks));
#ifdef KR_SIM_PHASE_TIMERS
    std::vector<std::vector<double>> phaseTimes(kPhaseNames.size() + 1);
    std::array<int64_t, kPhaseNames.size()> nanos{};
#endif
    for (int t = 0; t < ticks; ++t) {
        refill.apply(simulation.state());
        think(inputs, simulation.state().tick, &thinkTimes);
        events.clear();
        const Clock::time_point start = Clock::now();
        simulation.advance(inputs, events);
        const double us = microseconds(Clock::now() - start);
        step.push_back(us);
#ifdef KR_SIM_PHASE_TIMERS
        if (phases) {
            copyLastStepPhaseNanos(nanos);
            for (std::size_t p = 0; p < nanos.size(); ++p) {
                phaseTimes[p].push_back(static_cast<double>(nanos[p]) / 1000.0);
            }
            phaseTimes.back().push_back(us - static_cast<double>(nanos.back()) / 1000.0);
        }
#endif
    }
    // The scene the next advance would have been timed on: a bouncer that fell in the last tick is back, and anything
    // else that went (a mine that a kart set off) still counts as gone.
    refill.apply(simulation.state());
    result.liveEntitiesEnd = simulation.state().entityCount;

    // Corrections: a snapshot at an even tick, then restore and replay 19 ticks, with the inputs drawn beforehand.
    std::vector<double> replay;
    replay.reserve(static_cast<std::size_t>(replays));
    std::array<SeatInputs, kReplayTicks> replayInputs{};
    for (int r = 0; r < replays; ++r) {
        if (simulation.state().tick % kQuantizeEveryTicks != 0) {
            untimedAdvance();
        }
        refill.apply(simulation.state());
        const QuantizedWorld snapshot = simulation.quantizeNow();
        for (std::size_t i = 0; i < replayInputs.size(); ++i) {
            think(replayInputs[i], snapshot.tick + static_cast<Tick>(i));
        }
        const Clock::time_point start = Clock::now();
        simulation.restore(snapshot);
        for (const SeatInputs& tickInputs : replayInputs) {
            events.clear();
            simulation.advance(tickInputs, events);
        }
        replay.push_back(microseconds(Clock::now() - start));
        for (int i = 0; i < kTicksBetweenReplays; ++i) {
            untimedAdvance();
        }
    }

    result.refills = refill.refills();
    result.step = summarise(std::move(step));
    result.replay = summarise(std::move(replay));
    result.think = summarise(std::move(thinkTimes));
    result.botsActive = botInputs == 0 ? 0.0 : static_cast<double>(activeBotInputs) / botInputs;
#ifdef KR_SIM_PHASE_TIMERS
    if (phases) {
        for (std::vector<double>& times : phaseTimes) {
            result.phases.push_back(summarise(std::move(times)));
        }
    }
#else
    static_cast<void>(phases);
#endif
    return result;
}

// ---- the JSON ------------------------------------------------------------------------------------------------------

// A time in microseconds with two decimals, from std::to_chars: the same text on Linux and MinGW (never printf's %f).
void appendMicroseconds(std::string& out, double us)
{
    std::array<char, 64> text{};
    const auto [end, error] = std::to_chars(text.data(), text.data() + text.size(), us, std::chars_format::fixed, 2);
    out.append(text.data(), error == std::errc{} ? end : text.data());
}

void appendStats(std::string& out, std::string_view name, const Stats& s, bool timed)
{
    out += '"';
    out += name;
    out += "\": ";
    if (!timed) {
        out += "null";
        return;
    }
    const std::array<std::pair<std::string_view, double>, 5> fields{
        {{"mean", s.mean}, {"p50", s.p50}, {"p95", s.p95}, {"p99", s.p99}, {"max", s.max}}};
    out += '{';
    for (std::size_t i = 0; i < fields.size(); ++i) {
        out += i == 0 ? "\"" : ", \"";
        out += fields[i].first;
        out += "\": ";
        appendMicroseconds(out, fields[i].second);
    }
    out += '}';
}

#ifdef KR_SIM_PHASE_TIMERS
// Each part's mean and p95: the means add up to the step's, the p95s do not.
void appendPhases(std::string& out, const std::vector<Stats>& phases, bool timed)
{
    out += ",\n     \"phases_us\": {";
    for (std::size_t p = 0; p < phases.size(); ++p) {
        out += p == 0 ? "\"" : ", \"";
        out += p < kPhaseNames.size() ? kPhaseNames[p] : "advance_other";
        out += "\": ";
        if (!timed) {
            out += "null";
            continue;
        }
        out += "{\"mean\": ";
        appendMicroseconds(out, phases[p].mean);
        out += ", \"p95\": ";
        appendMicroseconds(out, phases[p].p95);
        out += '}';
    }
    out += '}';
}
#endif

[[nodiscard]] std::string toJson(const std::vector<RowResult>& results, bool smoke, std::string_view arena)
{
    const bool timed = !smoke;
    std::string out = "{\n  \"note\": \"single thread; valid only on a quiet machine, pinned to one core; times in "
                      "microseconds\",\n  \"version\": \"" +
                      core::versionLine() + "\",\n";
#ifdef KR_SIM_PHASE_TIMERS
    out += "  \"phase_timers\": true,\n";
#else
    out += "  \"phase_timers\": false,\n";
#endif
    out += timed ? "  \"smoke\": false,\n" : "  \"smoke\": true,\n";
    out += "  \"budgets_us\": {\"step_typical\": " + std::to_string(kStepTypicalBudgetUs) +
           ", \"step_worst\": " + std::to_string(kStepWorstBudgetUs) +
           ", \"replay19\": " + std::to_string(kReplayBudgetUs) + "},\n  \"results\": [\n";
    for (std::size_t r = 0; r < results.size(); ++r) {
        const RowResult& result = results[r];
        out += "    {\"config\": \"" + std::string(result.row.name) + "\", \"site\": \"" +
               (result.row.site == Site::Open ? "open" : "deck") + "\", \"karts\": " + std::to_string(kMaxKarts) +
               ", \"entities\": " + std::to_string(result.row.entities) +
               ", \"stress\": " + (result.row.stress ? "true" : "false") +
               ", \"combat\": " + (result.row.combat || result.row.bots || result.row.weapons ? "true" : "false") +
               (result.row.bots ? ", \"bots\": 7, \"arena\": \"" + std::string(arena) + "\"" : std::string()) +
               ",\n     \"live_entities_end\": " + std::to_string(result.liveEntitiesEnd) +
               ", \"refills\": " + std::to_string(result.refills) + ", \"ticks\": " + std::to_string(result.ticks) +
               ", \"replays\": " + std::to_string(result.replays) + ",\n     ";
        appendStats(out, "step_us", result.step, timed);
        out += ",\n     ";
        appendStats(out, "replay19_us", result.replay, timed);
        if (result.row.bots) {
            const std::array<std::pair<std::string_view, double>, 3> think{{{"think_p50_us", result.think.p50},
                                                                            {"think_p95_us", result.think.p95},
                                                                            {"think_p99_us", result.think.p99}}};
            for (std::size_t i = 0; i < think.size(); ++i) {
                out += i == 0 ? ",\n     \"" : ", \"";
                out += think[i].first;
                out += "\": ";
                if (timed) {
                    appendMicroseconds(out, think[i].second);
                } else {
                    out += "null";
                }
            }
            char active[16];
            std::snprintf(active, sizeof active, "%.4f", result.botsActive);
            out += ", \"bots_active\": ";
            out += active;
        }
#ifdef KR_SIM_PHASE_TIMERS
        if (!result.phases.empty()) {
            appendPhases(out, result.phases, timed);
        }
#endif
        out += r + 1 < results.size() ? "\n    },\n" : "\n    }\n";
    }
    out += "  ]\n}\n";
    return out;
}

} // namespace

int runSimBenchTo(std::span<const std::string_view> args, const std::function<void(std::string_view)>& out,
                  const BotFactory& bots)
{
    Options options;
    if (!parse(args, options)) {
        return 2;
    }
    if (options.bots && !bots) {
        static_cast<void>(usageError("this caller has no bots (the kartrush binary has) for", "--bots"));
        return 2;
    }
    const std::vector<Row> rows = selectRows(options, static_cast<bool>(bots));
    if (rows.empty()) {
        KR_LOG_ERROR("--bench-sim: no row matches the selection (the stress row is deck/64 only, the combat row open "
                     "only, the weapons row open/64 only)");
        return 2;
    }
    const int warmupTicks = options.smoke ? kSmokeWarmupTicks : kWarmupTicks;
    const int ticks = options.ticks.value_or(options.smoke ? kSmokeTicks : kTimedTicks);
    const int replays = options.replays.value_or(options.smoke ? kSmokeReplays : kTimedReplays);
    if (!options.smoke) {
        std::fputs("--bench-sim: the timings are valid only on a quiet machine, pinned to one core\n", stderr);
    }

    // One world for every row, built here on the calling thread, which runs them all (ADR-002 rule 6).
    const ArenaDef arena = arenaDef(options.arena);
    const auto world = std::make_shared<const PhysicsWorld>(arena, HandlingDef{});
    std::vector<RowResult> results;
    bool allLive = true;
    for (const Row& row : rows) {
        results.push_back(runRow(world, arena, row, warmupTicks, ticks, replays, options.phases, bots));
        const uint32_t live = results.back().liveEntitiesEnd;
        // The stress, combat and bots rows are reported only: their entities come and go.
        if (!row.stress && !row.combat && !row.bots && live != static_cast<uint32_t>(row.entities)) {
            KR_LOG_ERROR("--bench-sim: %.*s ended with %u live entities, not %d", static_cast<int>(row.name.size()),
                         row.name.data(), static_cast<unsigned>(live), row.entities);
            allLive = false;
        }
    }
    out(toJson(results, options.smoke, arena.name));
    return allLive ? 0 : 1;
}

int runSimBench(std::span<const std::string_view> args, const BotFactory& bots)
{
    bool written = true;
    const int code = runSimBenchTo(
        args,
        [&written](std::string_view json) {
            written = written && std::fwrite(json.data(), 1, json.size(), stdout) == json.size();
        },
        bots);
    if (!written) {
        KR_LOG_ERROR("--bench-sim: cannot write the JSON to standard output");
        return 1;
    }
    return code;
}

} // namespace kr::sim
