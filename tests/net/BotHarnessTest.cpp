// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The harness's bot seats and D15's soak metrics (M4 Task 5): server seats made by a BotFactory, their stuck runs,
// kills, deaths, pickups, environment deaths and input repeats, the bot gates of botBudgetsOk(), the JSON's bot keys
// and --sim-match's --bot-skill. Each gate is proved on hand-built reports, one field flipped at a time (review I4),
// and the measured figures on whole runs with fake factories, so nothing here waits on the real brains (P10: the tools
// receive bots only through sim/tools/BotHook.hpp).
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "net/server/MatchServer.hpp"
#include "net/tools/MatchHarness.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/tools/BotHook.hpp"
#include "sim/tools/ScriptedDriver.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/Arenas.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace kr::net;
using kr::sim::BotFactory;
using kr::sim::BotLevel;
using kr::sim::BotRequest;
using kr::sim::EventKind;
using kr::sim::InputCmd;
using kr::sim::SeatDriver;
using kr::sim::SimEvent;
using kr::sim::Tick;
using kr::sim::WorldState;

namespace {

#ifdef KR_SANITIZE
constexpr bool kSanitized = true;
#else
constexpr bool kSanitized = false;
#endif

// The soak's shape at a smaller scale: eight bot seats and no client, combat, the match ending 3 s before the run.
// Under KR_SANITIZE (a Debug build, Jolt included) 15 s instead of 60.
constexpr double kRunSeconds = kSanitized ? 15.0 : 60.0;
constexpr double kMatchSeconds = kRunSeconds - 3.0;
// A kart that never leaves its spawn's disc is stuck for the whole match: 57 s, held to 50 (12 s, held to 10).
constexpr double kStuckFloorSeconds = kSanitized ? 10.0 : 50.0;

[[nodiscard]] MatchRunOptions botSoak(BotFactory factory, BotLevel level = BotLevel::Normal)
{
    MatchRunOptions o;
    o.clients = 0;
    o.serverSeats = 8;
    o.seconds = kRunSeconds;
    o.rules.combat = true;
    o.rules.matchTicks = static_cast<uint32_t>(kMatchSeconds * kr::sim::kTickHz);
    o.botLevel = level;
    o.bots = std::move(factory);
    return o;
}

// A factory whose every driver is `drive`, a plain function of the plan tick.
[[nodiscard]] BotFactory factoryOf(InputCmd (*drive)(Tick planTick))
{
    return [drive](const BotRequest&) {
        return SeatDriver([drive](const WorldState&, uint8_t, Tick planTick) { return drive(planTick); });
    };
}

// "Parked": always neutral.
[[nodiscard]] InputCmd parked(Tick)
{
    return {};
}

// "Rocking": full throttle or full reverse, held 15 ticks, each time towards where the kart started, judged on where it
// will be in 0.6 s: it swings back and forth at up to about 10 m/s and stays within about 3.5 m of its start
// (measured). A blind swap every 30 ticks drifts away instead, as reverse is weaker than forward, and a 30-tick hold
// behind the 12-tick plan delay pumps the swing up past 10 m. The top planar speed any of its karts reached goes to
// `topSpeed`.
[[nodiscard]] BotFactory rockingFactory(float& topSpeed)
{
    return [&topSpeed](const BotRequest&) {
        return SeatDriver([&topSpeed, start = std::optional<kr::core::Vec3>{},
                           throttle = int8_t{0}](const WorldState& w, uint8_t seat, Tick planTick) mutable {
            const kr::sim::KartState& kart = w.karts[seat];
            if (!start) {
                start = kart.position;
            }
            if (planTick % 15 == 0) {
                const kr::core::Vec3 forward = kr::core::rotate(kart.orientation, {0.0f, 0.0f, 1.0f});
                const float ahead = kr::core::dot(kart.position - *start + kart.velocity * 0.6f, forward);
                throttle = ahead > 0.0f ? int8_t{-127} : int8_t{127};
            }
            topSpeed = std::max(topSpeed, kr::core::length({kart.velocity.x, 0.0f, kart.velocity.z}));
            InputCmd cmd;
            cmd.throttle = throttle;
            return cmd;
        });
    };
}

// S1's scripted driver for the seat, firing every `fireEvery` ticks (0: never), made fresh for each request.
[[nodiscard]] BotFactory scriptedFactory(uint16_t fireEvery, std::vector<BotRequest>* requests = nullptr)
{
    return [fireEvery, requests](const BotRequest& request) {
        if (requests != nullptr) {
            requests->push_back(request);
        }
        return SeatDriver(
            [driver = kr::sim::mixedDriverFor(request.seat, kr::sim::Site::Open, fireEvery)](
                const WorldState& w, uint8_t seat, Tick planTick) mutable { return driver.think(w, seat, planTick); });
    };
}

// The keys of a toJson() object, in order: one key per line.
[[nodiscard]] std::vector<std::string> jsonKeys(const std::string& json)
{
    std::vector<std::string> keys;
    for (size_t at = json.find("\n  \""); at != std::string::npos; at = json.find("\n  \"", at + 1)) {
        const size_t start = at + 4;
        keys.push_back(json.substr(start, json.find('"', start) - start));
    }
    return keys;
}

// The JSON's lines, for the cases that compare two reports' texts line by line.
[[nodiscard]] std::vector<std::string> jsonLines(const std::string& json)
{
    std::vector<std::string> lines;
    size_t start = 0;
    for (size_t end = json.find('\n'); end != std::string::npos; end = json.find('\n', start)) {
        lines.push_back(json.substr(start, end - start));
        start = end + 1;
    }
    lines.push_back(json.substr(start));
    return lines;
}

// Task 6 adds bot_max_loiter_s after bot_max_stuck_s (the wave-A review's I1; ruling R-M4-1).
constexpr std::array<const char*, 9> kBotKeys{"bot_seats",         "bot_level",       "bot_kills",
                                              "bot_kills_per_min", "bot_env_deaths",  "bot_max_stuck_s",
                                              "bot_max_loiter_s",  "bot_min_pickups", "bot_input_repeat"};

// A combat report with eight bot seats that passes every gate, each bot figure at its gate's boundary.
[[nodiscard]] MatchRunReport goodBotReport()
{
    MatchRunReport r;
    r.serverTicks = 10'800;
    r.eventsAgree = true; // no client: true
    r.combat = true;
    r.standingsAgree = true;
    r.combatTally = {8, 9, 1, 30};
    r.botSeats = 8;
    r.botLevel = BotLevel::Hard;
    r.botKills = 8;
    r.botKillsPerMinute = kBotKillsPerMinuteGate;
    r.botEnvDeaths = kBotEnvDeathsGate;
    r.botMaxStuckSeconds = kBotStuckGateSeconds;
    r.botMaxLoiterSeconds = kBotLoiterGateSeconds;
    r.botMinPickups = kBotPickupsGate;
    r.botInputRepeat = 0.8;
    return r;
}

} // namespace

TEST_SUITE("net/bot-harness") {
TEST_CASE("D15's gates: a hand-built report passes, and each bot figure flipped alone fails botBudgetsOk and budgetsOk")
{
    const MatchRunReport good = goodBotReport();
    REQUIRE(good.botBudgetsOk());
    REQUIRE(good.budgetsOk());
    CHECK(kBotStuckGateSeconds == 5.0);
    CHECK(kBotStuckRadiusM == 5.0f);
    CHECK(kBotEnvDeathsGate == 1u);
    CHECK(kBotKillsPerMinuteGate == 2.5);
    CHECK(kBotPickupsGate == 1u);
    CHECK(kBotLoiterGateSeconds == 15.0);
    CHECK(kBotLoiterRadiusM == 12.0f);

    struct Flip {
        const char* key;
        std::function<void(MatchRunReport&)> apply;
    };
    const std::vector<Flip> flips{
        {"bot_max_stuck_s", [](MatchRunReport& r) { r.botMaxStuckSeconds = 5.1; }},
        {"bot_max_loiter_s", [](MatchRunReport& r) { r.botMaxLoiterSeconds = 15.1; }},
        {"bot_env_deaths", [](MatchRunReport& r) { r.botEnvDeaths = 2; }},
        {"bot_kills_per_min", [](MatchRunReport& r) { r.botKillsPerMinute = 2.4; }},
        {"bot_min_pickups", [](MatchRunReport& r) { r.botMinPickups = 0; }},
    };
    const std::vector<std::string> goodLines = jsonLines(good.toJson());
    for (const Flip& flip : flips) {
        INFO(flip.key);
        MatchRunReport r = good;
        flip.apply(r);
        CHECK_FALSE(r.botBudgetsOk());
        CHECK_FALSE(r.budgetsOk());
        // Only that figure differs: its line and budgets_ok's, nothing else (M3's own combat clause still holds).
        const std::vector<std::string> lines = jsonLines(r.toJson());
        REQUIRE(lines.size() == goodLines.size());
        std::vector<std::string> changed;
        for (size_t i = 0; i < lines.size(); ++i) {
            if (lines[i] != goodLines[i]) {
                changed.push_back(jsonKeys("\n" + lines[i]).at(0));
            }
        }
        CHECK(changed == std::vector<std::string>{flip.key, "budgets_ok"});
    }
}

TEST_CASE("D15's kill and pickup floors hold with combat only; a run with no bot seat is not judged on bot figures")
{
    MatchRunReport r = goodBotReport();
    r.combat = false;
    r.botKillsPerMinute = 0;
    r.botMinPickups = 0;
    CHECK(r.botBudgetsOk());
    CHECK(r.budgetsOk());
    r.botMaxStuckSeconds = 30;
    CHECK_FALSE(r.botBudgetsOk());
    CHECK_FALSE(r.budgetsOk());
    r.botSeats = 0; // scripted seats or none: M1's and M3's runs, judged as before
    CHECK(r.budgetsOk());
}

TEST_CASE("the bot keys come after M3's keys and before budgets_ok, in Contracts' order, only with bot seats")
{
    MatchRunReport r = goodBotReport();
    r.botKills = 12;
    r.botKillsPerMinute = 4.0;
    r.botMaxStuckSeconds = 2.5;
    r.botInputRepeat = 0.75;
    const std::string json = r.toJson();
    const std::vector<std::string> keys = jsonKeys(json);
    const auto at = std::find(keys.begin(), keys.end(), "false_wreck_rate");
    REQUIRE(at != keys.end());
    REQUIRE(keys.end() - at == 1 + 9 + 2);
    CHECK(std::vector<std::string>(at + 1, at + 10) == std::vector<std::string>(kBotKeys.begin(), kBotKeys.end()));
    CHECK(*(at + 10) == "budgets_ok");
    r.botMaxLoiterSeconds = 7.25;
    const std::string withLoiter = r.toJson();
    CHECK(withLoiter.find("\"bot_max_loiter_s\": 7.250") != std::string::npos);
    for (const char* line : {"\"bot_seats\": 8", "\"bot_level\": \"hard\"", "\"bot_kills\": 12",
                             "\"bot_kills_per_min\": 4.000", "\"bot_env_deaths\": 1", "\"bot_max_stuck_s\": 2.500",
                             "\"bot_min_pickups\": 1", "\"bot_input_repeat\": 0.7500"}) {
        CHECK_MESSAGE(json.find(line) != std::string::npos, line);
    }
    r.botSeats = 0;
    const std::string plain = r.toJson();
    for (const char* key : kBotKeys) {
        CHECK_MESSAGE(plain.find(std::string("\"") + key + "\"") == std::string::npos, key);
    }
}

TEST_CASE("tallySeats: a wreck is the victim's death and the credited seat's kill, an uncredited Void one an "
          "environment death; a pickup is the picker's")
{
    const auto wreck = [](uint8_t victim, uint8_t credited, kr::sim::DamageCause cause) {
        return SimEvent{100, EventKind::KartWrecked, victim, credited, static_cast<uint8_t>(cause), 0};
    };
    const std::vector<SimEvent> events{
        wreck(2, kr::sim::kNoSeat, kr::sim::DamageCause::Void), // fell off alone: an environment death
        wreck(3, 1, kr::sim::DamageCause::Void),                // knocked off: a kill, not the environment
        wreck(4, 1, kr::sim::DamageCause::Rocket),
        wreck(5, kr::sim::kNoSeat, kr::sim::DamageCause::Mine), // uncredited, but not the void
        {120, EventKind::LootPicked, 6, kr::sim::kNoSeat, 1, 3},
        {130, EventKind::LootPicked, 6, kr::sim::kNoSeat, 2, 4},
        {140, EventKind::KartBump, 0, 1, 0, 0},
    };
    const SeatTally t = tallySeats(events);
    CHECK(t.envDeaths == std::array<uint32_t, 8>{0, 0, 1, 0, 0, 0, 0, 0});
    CHECK(t.kills == std::array<uint32_t, 8>{0, 2, 0, 0, 0, 0, 0, 0});
    CHECK(t.deaths == std::array<uint32_t, 8>{0, 0, 1, 1, 1, 1, 0, 0});
    CHECK(t.pickups == std::array<uint32_t, 8>{0, 0, 0, 0, 0, 0, 2, 0});
}

TEST_CASE("\"parked\" bots, always neutral, are stuck for the whole match, and every input repeats")
{
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(botSoak(factoryOf(&parked)), &detail);
    CHECK(r.botSeats == 8);
    CHECK(r.botMaxStuckSeconds >= kStuckFloorSeconds);
    CHECK(r.botMaxStuckSeconds <= kMatchSeconds + 0.1);
    for (const double seconds : detail.seatMaxStuckSeconds) {
        CHECK(seconds >= kStuckFloorSeconds);
    }
    CHECK(r.botInputRepeat == 1.0);
    CHECK(r.botKills == 0);
    CHECK(r.botMinPickups == 0);
    CHECK_FALSE(r.botBudgetsOk());
    CHECK_FALSE(r.budgetsOk());
}

TEST_CASE("\"rocking\" bots, forward and back every 15 ticks, are stuck too: progress, not speed (review I5)")
{
    float topSpeed = 0;
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(botSoak(rockingFactory(topSpeed)), &detail);
    // They swing well past a speed rule's 1 m/s, which a run of slow ticks would reset on every swing.
    CHECK(topSpeed > 3.0f);
    CHECK(r.botMaxStuckSeconds >= kStuckFloorSeconds);
    for (const double seconds : detail.seatMaxStuckSeconds) {
        CHECK(seconds >= kStuckFloorSeconds);
    }
    // At most one change every 15 ticks, and they did change.
    CHECK(r.botInputRepeat >= 14.0 / 15.0);
    CHECK(r.botInputRepeat < 1.0);
    CHECK_FALSE(r.botBudgetsOk());
}

TEST_CASE("\"circling\" bots, full lock at 8 m/s, leave the 5 m disc every lap but never the 12 m one: loitering "
          "(review I1)")
{
    // Full lock at about 8 m/s drives a circle about 4.7 m across the middle (9.4 m wide): out of D15's 5 m disc on
    // every lap, so the stuck rule never sees it, and inside the loiter rule's 12 m.
    const BotFactory circling = [](const BotRequest&) {
        return SeatDriver([](const WorldState& w, uint8_t seat, Tick) {
            const kr::sim::KartState& k = w.karts[seat];
            const float speed = kr::core::length({k.velocity.x, 0.0f, k.velocity.z});
            return InputCmd{127, static_cast<int8_t>(speed < 8.0f ? 127 : 0), 0, 0};
        });
    };
    // Judged on the loiter alone: without combat there is no kill or pickup floor, and the run is long enough, even
    // under the sanitizers, for a circle to outlast the 15 s gate.
    MatchRunOptions o = botSoak(circling);
    o.rules.combat = false;
    o.seconds = kSanitized ? 20.0 : kRunSeconds;
    const MatchRunReport r = runLoopbackMatch(o);
    MESSAGE("stuck at most " << r.botMaxStuckSeconds << " s, loitering " << r.botMaxLoiterSeconds << " s");
    CHECK(r.botMaxStuckSeconds < kBotStuckGateSeconds);
    CHECK(r.botMaxLoiterSeconds > kBotLoiterGateSeconds);
    CHECK(r.botEnvDeaths == 0);
    CHECK_FALSE(r.botBudgetsOk());
}

TEST_CASE("bot_input_repeat counts the match only: a bot's neutral input after the end is not a repeat (review M1)")
{
    // A steer that changes on every tick of the match, then the neutral input every bot gives after the end.
    MatchRunOptions o = botSoak(factoryOf(&parked));
    const Tick end = o.rules.matchTicks;
    o.bots = [end](const BotRequest&) {
        return SeatDriver([end](const WorldState&, uint8_t, Tick planTick) {
            return planTick >= end ? InputCmd{} : InputCmd{static_cast<int8_t>(planTick % 2 == 0 ? 64 : -64), 0, 0, 0};
        });
    };
    const MatchRunReport r = runLoopbackMatch(o);
    CHECK(r.serverTicks > end + 60); // the run went on past the end
    CHECK(r.botInputRepeat == 0.0);
}

TEST_CASE("bots that never fire kill nobody")
{
    const MatchRunReport r = runLoopbackMatch(botSoak(scriptedFactory(0)));
    CHECK(r.botSeats == 8);
    CHECK(r.botKills == 0);
    CHECK(r.botKillsPerMinute == 0.0);
    CHECK_FALSE(r.budgetsOk());
}

TEST_CASE("scripted bots that fire every 30 ticks: the per-seat figures are the server's events, tallied apart")
{
    std::vector<BotRequest> requests;
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(botSoak(scriptedFactory(30, &requests), BotLevel::Easy), &detail);

    // One request per server seat, before the match: the arena, the match's rules and seed, the seat, every seat a bot.
    REQUIRE(requests.size() == 8);
    for (size_t i = 0; i < requests.size(); ++i) {
        CHECK(static_cast<size_t>(requests[i].seat) == i);
        CHECK(requests[i].botMask == 0xFF);
        CHECK(requests[i].level == BotLevel::Easy);
        CHECK(requests[i].arena != nullptr);
        CHECK(requests[i].rules.combat);
        CHECK(requests[i].rules.matchTicks == static_cast<uint32_t>(kMatchSeconds * kr::sim::kTickHz));
        CHECK(requests[i].matchSeed == 1);
    }

    std::array<uint32_t, 8> kills{}, deaths{}, pickups{};
    for (const SimEvent& e : detail.audit.serverEvents) {
        if (e.kind == EventKind::KartWrecked) {
            ++deaths.at(e.seatA);
            if (e.seatB != kr::sim::kNoSeat) {
                ++kills.at(e.seatB);
            }
        } else if (e.kind == EventKind::LootPicked) {
            ++pickups.at(e.seatA);
        }
    }
    CHECK(detail.seatKills == kills);
    CHECK(detail.seatDeaths == deaths);
    CHECK(detail.seatPickups == pickups);
    uint32_t killSum = 0, pickupSum = 0;
    for (size_t s = 0; s < 8; ++s) {
        killSum += kills[s];
        pickupSum += pickups[s];
    }
    REQUIRE(pickupSum > 0); // not a vacuous equality
    CHECK(r.botKills == killSum);
    CHECK(r.botMinPickups == *std::min_element(pickups.begin(), pickups.end()));
    CHECK(r.botKillsPerMinute == doctest::Approx(killSum * 60.0 / kMatchSeconds));
    CHECK(r.botInputRepeat >= 0.0);
    CHECK(r.botInputRepeat <= 1.0);
    CHECK(r.botMaxStuckSeconds ==
          *std::max_element(detail.seatMaxStuckSeconds.begin(), detail.seatMaxStuckSeconds.end()));

    const std::string json = r.toJson();
    INFO(json);
    size_t previous = json.find("\"false_wreck_rate\"");
    REQUIRE(previous != std::string::npos);
    for (const char* key : kBotKeys) {
        const size_t at = json.find(std::string("\"") + key + "\"");
        CHECK_MESSAGE(at > previous, key);
        previous = at;
    }
    CHECK(json.find("\"budgets_ok\"") > previous);
    CHECK(json.find("\"bot_level\": \"easy\"") != std::string::npos);
}

TEST_CASE("one client and seven bots: the bot mask names the server's seats, and the client is the human")
{
    std::vector<BotRequest> requests;
    MatchRunOptions o;
    o.clients = 1;
    o.serverSeats = 7;
    o.seconds = 1;
    o.botLevel = BotLevel::Normal;
    o.bots = scriptedFactory(0, &requests);
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(o, &detail);
    CHECK(r.botSeats == 7);
    REQUIRE(requests.size() == 7);
    for (const BotRequest& request : requests) {
        CHECK(request.botMask == 0x7F);
    }
    REQUIRE(detail.clients.size() == 1);
    CHECK(detail.clients[0].seat == 7);
}

TEST_CASE("server seats without a level are M1's scripted brains: no bot seat, and no bot key in the JSON")
{
    bool called = false;
    MatchRunOptions o;
    o.clients = 0;
    o.serverSeats = 8;
    o.seconds = 2;
    o.bots = [&called](const BotRequest&) {
        called = true;
        return SeatDriver([](const WorldState&, uint8_t, Tick) { return InputCmd{}; });
    };
    const MatchRunReport r = runLoopbackMatch(o);
    CHECK_FALSE(called);
    CHECK(r.botSeats == 0);
    CHECK(r.budgetsOk());
    const std::string json = r.toJson();
    for (const char* key : kBotKeys) {
        CHECK_MESSAGE(json.find(std::string("\"") + key + "\"") == std::string::npos, key);
    }
    CHECK(jsonKeys(json).size() == 25); // M1's keys, as before, and M6 Task 16's "arena" (review I4)
}

TEST_CASE("a bot run with no factory, or in real time, cannot be made: it fails the gates and makes no bot")
{
    // Refused before anything runs: no tick (a run that cannot be made returns an empty report).
    MatchRunOptions noFactory = botSoak({});
    noFactory.seconds = 5;
    const MatchRunReport refused = runLoopbackMatch(noFactory);
    CHECK(refused.serverTicks == 0);
    CHECK_FALSE(refused.budgetsOk());

    bool called = false;
    MatchRunOptions realtime = botSoak([&called](const BotRequest&) {
        called = true;
        return SeatDriver([](const WorldState&, uint8_t, Tick) { return InputCmd{}; });
    });
    realtime.rules = {}; // combat refuses real time on its own
    realtime.realtime = true;
    realtime.seconds = 1;
    const MatchRunReport refusedRealtime = runLoopbackMatch(realtime);
    CHECK(refusedRealtime.serverTicks == 0);
    CHECK_FALSE(refusedRealtime.budgetsOk());
    CHECK_FALSE(called);
}

TEST_CASE("--bot-skill: a level for the --bots seats; refused with no bot seat, an unknown level or --realtime")
{
    std::string error;
    {
        const std::vector<std::string_view> args{"--combat", "--bots", "8", "--bot-skill", "hard"};
        const auto o = parseSimMatchArgs(args, error);
        REQUIRE(o.has_value());
        CHECK(o->botLevel == BotLevel::Hard);
        CHECK(o->serverSeats == 8);
        CHECK(o->clients == 0);
    }
    {
        const std::vector<std::string_view> args{"--bots=3", "--bot-skill=easy"};
        const auto o = parseSimMatchArgs(args, error);
        REQUIRE(o.has_value());
        CHECK(o->botLevel == BotLevel::Easy);
    }
    {
        const std::vector<std::string_view> args{"--bots", "8"};
        const auto o = parseSimMatchArgs(args, error);
        REQUIRE(o.has_value());
        CHECK_FALSE(o->botLevel.has_value()); // M1's scripted seats
    }
    const std::vector<std::vector<std::string_view>> bad{
        {"--bots", "8", "--bot-skill", "medium"},
        {"--bots", "8", "--bot-skill"},
        {"--bot-skill", "normal"},
        {"--bots", "0", "--bot-skill", "normal"},
        {"--bots", "2", "--bot-skill", "normal", "--realtime"},
    };
    for (const std::vector<std::string_view>& args : bad) {
        INFO(std::string(args.back()));
        error.clear();
        CHECK_FALSE(parseSimMatchArgs(args, error).has_value());
        CHECK_FALSE(error.empty());
    }
}

TEST_CASE("kartrush --sim-match --bot-skill needs a factory: without one it is a usage error, with one it prints the "
          "bot keys")
{
    const std::vector<std::string_view> args{"--bots", "8", "--bot-skill", "easy", "--seconds", "2"};
    std::string text;
    const auto sink = [&text](std::string_view piece) { text += piece; };
    CHECK(runSimMatchTo(args, sink) == 2);
    CHECK(text.empty());

    std::vector<BotRequest> requests;
    const int code = runSimMatchTo(args, sink, scriptedFactory(0, &requests));
    CHECK((code == 0 || code == 1));
    CHECK(requests.size() == 8);
    CHECK(text.find("\"bot_seats\": 8") != std::string::npos);
    CHECK(text.find("\"bot_level\": \"easy\"") != std::string::npos);

    std::string help;
    const std::vector<std::string_view> helpArgs{"--help"};
    CHECK(runSimMatchTo(helpArgs, [&help](std::string_view piece) { help += piece; }) == 0);
    CHECK(help.find("--bot-skill") != std::string::npos);
}
TEST_CASE("--arena (M6 Task 16, review I4): the arena reaches the server, the client and the bots; the report names "
          "it")
{
    std::vector<std::string> arenas; // each bot request's arena, by name
    MatchRunOptions o;
    o.clients = 1;
    o.serverSeats = 7;
    o.seconds = 2;
    o.arenaId = 1; // ArenaIds' lava-isle
    o.botLevel = BotLevel::Normal;
    o.bots = [&arenas](const BotRequest& request) {
        arenas.push_back(request.arena != nullptr ? request.arena->name : "");
        return SeatDriver([](const WorldState&, uint8_t, Tick) { return InputCmd{}; }); // parked
    };
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(o, &detail);
    INFO(r.toJson());

    CHECK(arenas == std::vector<std::string>(7, "lava-isle"));
    CHECK(r.clientsSynced == 1); // Welcome's arena id is the client's own
    CHECK(r.spuriousCorrections == 0);
    // The server's world is Lava Isle: each parked bot is still on its Lava Isle spawn.
    REQUIRE(detail.serverFinal.has_value());
    const kr::sim::ArenaDef lava = kr::sim::lavaIsle();
    for (uint8_t seat = 0; seat < 7; ++seat) {
        INFO("seat " << int{seat});
        const kr::core::Vec3 at = detail.serverFinal->karts[seat].position;
        const kr::core::Vec3 spawn = lava.spawns[seat].ground;
        CHECK((at.x - spawn.x) * (at.x - spawn.x) + (at.z - spawn.z) * (at.z - spawn.z) < 0.25f);
    }
    CHECK(r.toJson().find("\n  \"arena\": \"lava-isle\",\n") != std::string::npos);
}
} // TEST_SUITE("net/bot-harness")
