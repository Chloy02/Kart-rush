// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Practice's local match in virtual time (--fixed-step): the server pumped inline on this thread, one tick per frame.
// The real-time half, with the server on its own thread, is LocalMatchRealtimeTest.cpp. Also the skeleton's keyboard
// path into the match: the keys to levels and actions (the placeholder that Task 2 completes), Input's virtual keys,
// and the script commands that press them. And M3's combat match (Task 12): fire through FireEdges, the armed karts,
// the end, and the practice screen's pure parts (game/practice): the phases, each cue's effect, the camera's seat and
// the match HUD's model. And M5's online mode (Task 9): a LocalMatch on a LobbyClient's match transport, against a
// Room pumped inline, and the host's settings keys (game/online).
#include "game/app/LocalMatch.hpp"

#include "bots/BotFactory.hpp"
#include "core/FpEnv.hpp"
#include "core/Pose.hpp"
#include "core/Vec3.hpp"
#include "game/app/Automation.hpp"
#include "game/app/Input.hpp"
#include "game/app/InputMap.hpp"
#include "game/app/LaunchOptions.hpp"
#include "game/app/MatchFeed.hpp"
#include "game/app/PracticeSetup.hpp"
#include "game/audio/Sfx.hpp"
#include "game/audio/Synth.hpp"
#include "game/render/Particles.hpp"
#include "game/render/RenderList.hpp"
#include "game/save/Cosmetics.hpp"
#include "game/save/Progression.hpp"
#include "game/screens/OnlineScreen.hpp"
#include "game/screens/PracticeScreen.hpp"
#include "game/screens/Screens.hpp"
#include "game/ui/Hud.hpp"
#include "net/Clock.hpp"
#include "net/client/EventLedger.hpp"
#include "net/client/PredictedClient.hpp"
#include "net/lobby/LobbyClient.hpp"
#include "net/lobby/Room.hpp"
#include "net/model/ArenaIds.hpp"
#include "net/model/OnlineRules.hpp"
#include "net/model/Wire.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "net/transport/Transport.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/match/MatchState.hpp"
#include "sim/match/Standings.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/tools/BotHook.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/Arenas.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <xmmintrin.h>

using kr::game::Action;
using kr::game::DeviceState;
using kr::game::Input;
using kr::game::Key;
using kr::game::LocalMatch;
using kr::game::LocalMatchConfig;
using kr::sim::InputCmd;

namespace {

constexpr InputCmd kFullThrottle{0, 127, 0, 0};

LocalMatchConfig virtualMatch(int karts)
{
    LocalMatchConfig cfg;
    cfg.karts = karts;
    cfg.virtualTime = true;
    return cfg;
}

void pump(LocalMatch& match, int frames)
{
    for (int i = 0; i < frames; ++i) {
        match.pump();
    }
}

// How far seat 0 has gone from its spawn along the spawn's heading (sin yaw, 0, cos yaw): M1's "moved" measure.
float alongSpawnHeading(const LocalMatch& match)
{
    const kr::sim::SpawnPoint spawn = kr::sim::provingGrounds().spawns[0];
    const kr::core::Vec3 heading{std::sin(spawn.yawRad), 0.0f, std::cos(spawn.yawRad)};
    return dot(match.client().predicted().karts[0].position - spawn.ground, heading);
}

DeviceState holding(const std::vector<Key>& keys)
{
    DeviceState d;
    for (const Key k : keys) {
        d.keys[static_cast<size_t>(k)] = true;
    }
    return d;
}

// Puts the thread's MXCSR back as it was at the end of a case.
class MxcsrRestorer {
  public:
    MxcsrRestorer() : saved_(_mm_getcsr()) {}
    ~MxcsrRestorer() { _mm_setcsr(saved_); }
    MxcsrRestorer(const MxcsrRestorer&) = delete;
    MxcsrRestorer& operator=(const MxcsrRestorer&) = delete;

  private:
    unsigned int saved_;
};

} // namespace

TEST_SUITE("game/local-match") {
TEST_CASE("virtual time, 2 karts: W from the keyboard drives seat 0 at least 5 m along its spawn's heading in 180 "
          "pumps; seat 1 is a server-side bot")
{
    LocalMatch match(virtualMatch(2));
    const InputCmd w = kr::game::mapDrive(holding({Key::W}));
    REQUIRE(w == kFullThrottle);
    match.setLocalInput(w);
    pump(match, 180);

    REQUIRE(match.client().synced());
    CHECK(match.client().seat() == 0);
    const auto& karts = match.client().predicted().karts;
    CHECK(karts[0].active == 1);
    CHECK(karts[1].active == 1);
    CHECK(karts[2].active == 0);
    CHECK(alongSpawnHeading(match) >= 5.0f);
}

// The farthest seat 0 gets from its spawn in `frames` pumps, with `hold` as the local input before each one, once it
// is in the match (before that it sits at the origin), and its position at the end.
float farthestFromSpawn(const LocalMatchConfig& cfg, int frames, kr::core::Vec3* end = nullptr,
                        kr::sim::InputCmd hold = {})
{
    LocalMatch match(cfg);
    const kr::core::Vec3 spawn = kr::sim::provingGrounds().spawns[0].ground;
    float farthest = 0.0f;
    for (int i = 0; i < frames; ++i) {
        match.setLocalInput(hold);
        match.pump();
        const kr::sim::KartState& own = match.client().predicted().karts[0];
        if (own.active == 1) {
            farthest = std::max(farthest, length(own.position - spawn));
        }
    }
    REQUIRE(match.client().predicted().karts[0].active == 1);
    if (end != nullptr) {
        *end = match.client().predicted().karts[0].position;
    }
    return farthest;
}

TEST_CASE("autodrive: seat 0 drives itself, the same way every run, whatever setLocalInput says; without it, it stands")
{
    LocalMatchConfig cfg = virtualMatch(2);
    CHECK(farthestFromSpawn(cfg, 600) < 2.0f); // the control: neutral input leaves the kart about where it spawned

    cfg.autodrive = true;
    kr::core::Vec3 first, second;
    const float driven = farthestFromSpawn(cfg, 600, &first);
    CAPTURE(driven);
    CHECK(driven >= 5.0f);
    // Full reverse held all the way is ignored, so the same walk (wave-A review m4).
    farthestFromSpawn(cfg, 600, &second, kr::sim::InputCmd{0, -127, 0, 0});
    CHECK(first.x == second.x); // a fresh driver per run: the same walk
    CHECK(first.z == second.z);
}

TEST_CASE("autodrive, from the launch options: --autodrive and nothing else sets it")
{
    kr::game::LaunchOptions options;
    CHECK_FALSE(kr::game::matchConfigFrom(options).autodrive);
    options.autodrive = true;
    options.karts = 3;
    options.fixedStep = true;
    const LocalMatchConfig cfg = kr::game::matchConfigFrom(options);
    CHECK(cfg.autodrive);
    CHECK(cfg.karts == 3);
    CHECK(cfg.virtualTime);
}

TEST_CASE("virtual time, 1 kart: the match starts with the player alone (expectedSeats 1)")
{
    LocalMatch match(virtualMatch(1));
    pump(match, 30);
    REQUIRE(match.client().synced());
    CHECK(match.client().seat() == 0);
    CHECK(match.client().predicted().karts[0].active == 1);
    CHECK(match.client().predicted().karts[1].active == 0);
}

TEST_CASE("virtual time: the clock is at k x 1,000,000 / 60 us after pump k, in integer steps that never drift, and "
          "the client predicts one tick per frame")
{
    LocalMatch match(virtualMatch(2));
    CHECK(match.nowUs() == 0);
    int drifted = 0;
    kr::sim::Tick tickAt300 = 0;
    for (int64_t k = 1; k <= 600; ++k) {
        match.pump();
        drifted += match.nowUs() == k * 1'000'000 / 60 ? 0 : 1;
        if (k == 300) {
            tickAt300 = match.client().predictedTick();
        }
    }
    CHECK(drifted == 0);
    CHECK(match.nowUs() == 10'000'000);
    REQUIRE(match.client().synced());
    REQUIRE(tickAt300 > 0);
    const kr::sim::Tick ran = match.client().predictedTick() - tickAt300;
    CHECK(ran >= 298); // 300 frames: 300 ticks, give or take the tick clock's trim of its lead
    CHECK(ran <= 302);
    CHECK(match.client().stats().resyncs == 0);
}

TEST_CASE("stop(): both owner-thread counts are 0, and a second stop() changes nothing")
{
    for (const bool virtualTime : {true, false}) {
        CAPTURE(virtualTime);
        LocalMatchConfig cfg = virtualMatch(2);
        cfg.virtualTime = virtualTime;
        LocalMatch match(cfg);
        match.setLocalInput(kFullThrottle);
        pump(match, virtualTime ? 120 : 3); // real time: a few pumps on the wall clock, whatever they find
        match.stop();
        match.stop();
        CHECK(match.clientOwnerThreadViolations() == 0);
        CHECK(match.serverOwnerThreadViolations() == 0);
    }
}

TEST_CASE("the netcode runs in the simulation's floating-point state, and leaves the caller's as it found it")
{
    MxcsrRestorer restore;
    constexpr unsigned kPresentationMxcsr = 0x1F80; // the default: no flush-to-zero, as raylib and the driver run
    constexpr unsigned kSettings = 0xFFC0;          // every bit but the sticky exception flags
    _mm_setcsr(kPresentationMxcsr);
    LocalMatch match(virtualMatch(2));
    CHECK((_mm_getcsr() & kSettings) == kPresentationMxcsr);
    match.setLocalInput(kFullThrottle);
    pump(match, 60); // the input source asserts the sim's state on every predicted tick (Debug and ASan builds)
    REQUIRE(match.client().synced());
    CHECK((_mm_getcsr() & kSettings) == kPresentationMxcsr);
}

TEST_CASE("the keyboard placeholder: W, S, A, D and the arrows to levels, already canonical")
{
    CHECK(kr::game::mapDrive(DeviceState{}) == InputCmd{});
    const std::vector<std::pair<std::vector<Key>, InputCmd>> cases{
        {{Key::W}, {0, 127, 0, 0}},
        {{Key::Up}, {0, 127, 0, 0}},
        {{Key::S}, {0, -127, 0, 0}},
        {{Key::Down}, {0, -127, 0, 0}},
        {{Key::W, Key::S}, {}},
        {{Key::A}, {127, 0, 0, 0}},
        {{Key::Left}, {127, 0, 0, 0}},
        {{Key::D}, {-127, 0, 0, 0}},
        {{Key::Right}, {-127, 0, 0, 0}},
        {{Key::A, Key::D}, {}},
        {{Key::W, Key::D}, {-127, 127, 0, 0}},
        {{Key::Escape, Key::Q, Key::F11}, {}}, // actions never drive
    };
    for (const auto& [keys, want] : cases) {
        CAPTURE(static_cast<int>(keys.front()));
        CHECK(kr::game::mapDrive(holding(keys)) == want);
    }
}

TEST_CASE("the keyboard placeholder: Esc and P pause, Q quits, F11 and Alt + Enter go fullscreen, F12 screenshots")
{
    using kr::game::actionHeld;
    CHECK(actionHeld(holding({Key::Escape}), Action::Pause));
    CHECK(actionHeld(holding({Key::P}), Action::Pause));
    CHECK(actionHeld(holding({Key::Q}), Action::Quit));
    CHECK_FALSE(actionHeld(holding({Key::Q}), Action::Pause));
    CHECK(actionHeld(holding({Key::F11}), Action::Fullscreen));
    CHECK(actionHeld(holding({Key::LeftAlt, Key::Enter}), Action::Fullscreen));
    CHECK(actionHeld(holding({Key::RightAlt, Key::Enter}), Action::Fullscreen));
    CHECK_FALSE(actionHeld(holding({Key::Enter}), Action::Fullscreen));
    CHECK_FALSE(actionHeld(holding({Key::LeftAlt}), Action::Fullscreen));
    CHECK(actionHeld(holding({Key::F12}), Action::Screenshot));
    for (const Action a : {Action::Pause, Action::Quit, Action::Fullscreen, Action::Screenshot}) {
        CHECK_FALSE(actionHeld(holding({Key::W, Key::A, Key::Space}), a));
    }
}

TEST_CASE("Input: a virtual key goes through the same mapping as a real one; pressed() is the frame it went down")
{
    Input input;
    input.setExclusiveVirtual(true); // a scripted run: no device reaches it
    input.setVirtualKey(Key::W, true);
    input.update();
    CHECK(input.state().keys[static_cast<size_t>(Key::W)]);
    CHECK(input.drive() == kFullThrottle);

    input.setVirtualKey(Key::Escape, true);
    input.update();
    CHECK(input.pressed(Action::Pause));
    input.update(); // still held: not pressed again
    CHECK_FALSE(input.pressed(Action::Pause));
    input.setVirtualKey(Key::Escape, false);
    input.update();
    CHECK_FALSE(input.pressed(Action::Pause));
    input.setVirtualKey(Key::P, true);
    input.update();
    CHECK(input.pressed(Action::Pause));

    input.setVirtualKey(Key::W, false);
    input.setVirtualKey(Key::P, false);
    input.update();
    CHECK(input.drive() == InputCmd{});
}

TEST_CASE("the keyboard path: a script names each Key by its enumerator in lower case")
{
    const std::vector<std::pair<std::string_view, Key>> names{
        {"w", Key::W},
        {"a", Key::A},
        {"s", Key::S},
        {"d", Key::D},
        {"up", Key::Up},
        {"down", Key::Down},
        {"left", Key::Left},
        {"right", Key::Right},
        {"space", Key::Space},
        {"enter", Key::Enter},
        {"escape", Key::Escape},
        {"p", Key::P},
        {"q", Key::Q},
        {"leftalt", Key::LeftAlt},
        {"rightalt", Key::RightAlt},
        {"f11", Key::F11},
        {"f12", Key::F12},
    };
    for (const auto& [name, key] : names) {
        CAPTURE(name);
        CHECK(kr::game::keyNamed(name) == key);
    }
    for (const std::string_view bad : {"", "W", "Escape", "esc", "fire", "count", "alt", "f1", " w"}) {
        CAPTURE(bad);
        CHECK_FALSE(kr::game::keyNamed(bad).has_value());
    }
}

TEST_CASE("the keyboard path: press, release, tap and wait-synced in a script")
{
    std::vector<kr::game::ScriptCommand> commands;
    std::string error;
    REQUIRE(kr::game::parseScript("wait-synced 300\npress w\ntap f11\ntap escape 3\nrelease w\n", commands, error));
    REQUIRE(commands.size() == 5);
    CHECK(commands[0].op == "wait-synced");
    CHECK(commands[0].frames == 300);
    CHECK(commands[1].op == "press");
    CHECK(commands[1].key == Key::W);
    CHECK(commands[2].op == "tap");
    CHECK(commands[2].key == Key::F11);
    CHECK(commands[2].frames == 1); // held for one frame unless the script says otherwise
    CHECK(commands[3].key == Key::Escape);
    CHECK(commands[3].frames == 3);
    CHECK(commands[4].op == "release");
    CHECK(commands[4].key == Key::W);

    for (const std::string_view bad : {"press", "press fire", "press W", "release w now", "tap", "tap w 0", "tap w -1",
                                       "tap w x", "tap w 2 3", "wait-synced", "wait-synced -1", "wait-synced x"}) {
        CAPTURE(bad);
        CHECK_FALSE(kr::game::parseScript("wait 1\n" + std::string(bad) + "\n", commands, error));
        CHECK(error.find("line 2") != std::string::npos);
    }
}
} // TEST_SUITE("game/local-match")

TEST_SUITE("game/local-match") {
// Seat 0's rockets that the ledger played over `frames` pumps.
int ownLaunches(LocalMatch& match, int frames)
{
    int launches = 0;
    for (int i = 0; i < frames; ++i) {
        match.pump();
        for (const kr::net::LedgerAction& a : match.client().ledger().actions()) {
            launches += a.kind == kr::net::LedgerActionKind::Play &&
                                a.event.kind == kr::sim::EventKind::EntitySpawned && a.event.seatA == 0
                            ? 1
                            : 0;
        }
    }
    return launches;
}

TEST_CASE("fire from the keyboard goes through FireEdges (D24): a hold fires once, and a tap that is down and up "
          "again between two pumps still fires")
{
    LocalMatchConfig cfg = virtualMatch(1);
    cfg.combat = false; // M1's test range: every fire press launches a test rocket (D1), which the ledger plays
    LocalMatch match(cfg);
    pump(match, 60);
    REQUIRE(match.client().synced());
    const InputCmd fire = kr::game::mapDrive(holding({Key::Space}));
    REQUIRE(fire.buttons == kr::sim::kFireHeld); // a level: the press is FireEdges' to make

    match.setLocalInput(fire);
    CHECK(ownLaunches(match, 30) == 1);
    match.setLocalInput({});
    CHECK(ownLaunches(match, 30) == 0);
    match.setLocalInput(fire);
    match.setLocalInput({}); // up again before the next tick: the latch keeps the press
    CHECK(ownLaunches(match, 30) == 1);
}

TEST_CASE("combat is on by default (D1), with --match-seconds and --armed-karts from the launch options")
{
    CHECK(LocalMatchConfig{}.combat);
    kr::game::LaunchOptions options;
    LocalMatchConfig cfg = kr::game::matchConfigFrom(options);
    CHECK(cfg.combat);
    CHECK(cfg.matchSeconds == 180);
    CHECK_FALSE(cfg.armedKarts);
    options.matchSeconds = 30;
    options.armedKarts = true;
    cfg = kr::game::matchConfigFrom(options);
    CHECK(cfg.matchSeconds == 30);
    CHECK(cfg.armedKarts);

    LocalMatch match(virtualMatch(1));
    CHECK(match.client().rules().combat);
    CHECK(match.client().rules().matchTicks == 180 * kr::sim::kTickHz);
}

TEST_CASE("each match has a seed of its own (review M4): 1 for the first, then 2, 3, ... after each play again, and "
          "the seed reaches the server's and the client's simulations")
{
    const kr::game::LaunchOptions options;
    CHECK(kr::game::matchConfigFrom(options).matchSeed == 1); // the first match's: the goldens and smokes keep it
    CHECK(kr::game::matchConfigFrom(options, 2).matchSeed == 2);
    CHECK(kr::game::matchConfigFrom(options, 3).matchSeed == 3);

    REQUIRE(kr::sim::emptyWorld(2).rngState != kr::sim::emptyWorld(1).rngState);
    LocalMatchConfig cfg = virtualMatch(1);
    cfg.matchSeed = 2;
    LocalMatch match(cfg);
    pump(match, 10); // synced, and nothing has drawn from the stream yet (no box taken)
    REQUIRE(match.client().synced());
    REQUIRE(match.serverState() != nullptr);
    CHECK(match.serverState()->rngState == kr::sim::emptyWorld(2).rngState);
    CHECK(match.client().predicted().rngState == kr::sim::emptyWorld(2).rngState);
}

// What the client confirmed while playToTheEnd ran.
struct Confirmed {
    int frames = 0, wrecks = 0, pickups = 0, respawns = 0;
};

// Pumps `match` until the client sees it over (at most 1,500 frames) and 2 s more, then holds the client's confirmed
// standings against the server's.
Confirmed playToTheEnd(LocalMatch& match)
{
    const kr::net::PredictedClient& client = match.client();
    kr::game::MatchFeed feed;
    int frames = 0, wrecks = 0, pickups = 0, respawns = 0;
    const auto frame = [&] {
        match.pump();
        ++frames;
        for (const kr::net::LedgerAction& a : client.ledger().actions()) {
            if (a.kind == kr::net::LedgerActionKind::Confirm) {
                wrecks += a.event.kind == kr::sim::EventKind::KartWrecked ? 1 : 0;
                pickups += a.event.kind == kr::sim::EventKind::LootPicked ? 1 : 0;
            }
        }
        feed.update(client.predictedTick(), client.ledger().actions(), client.predicted(), 0, 1.0f / 60.0f);
        for (const kr::game::FeedCue& cue : feed.cues()) {
            respawns += cue.kind == kr::game::CueKind::Respawn ? 1 : 0;
        }
    };
    while (frames < 1500 && !kr::sim::matchOver(client.predicted(), client.rules())) {
        frame();
    }
    REQUIRE(kr::sim::matchOver(client.predicted(), client.rules()));
    for (int i = 0; i < 120; ++i) { // 2 s more: the last snapshots arrive, and nothing scores after the end
        frame();
    }
    const kr::sim::WorldState* server = match.serverState();
    REQUIRE(server != nullptr);
    CHECK(client.confirmedMatch().seats == server->match.seats);
    const std::vector<kr::sim::StandingRow> ours =
        kr::sim::standings(client.confirmedMatch(), client.predicted().karts);
    const std::vector<kr::sim::StandingRow> theirs = kr::sim::standings(server->match, server->karts);
    REQUIRE(ours.size() == 8);
    REQUIRE(ours.size() == theirs.size());
    for (size_t i = 0; i < ours.size(); ++i) {
        CAPTURE(i);
        CHECK(ours[i].seat == theirs[i].seat);
        CHECK(ours[i].rank == theirs[i].rank);
        CHECK(ours[i].score == theirs[i].score);
        CHECK(ours[i].deaths == theirs[i].deaths);
    }
    MESSAGE("confirmed wrecks ", wrecks, ", pickups ", pickups, ", respawns ", respawns, " in ", frames, " frames");
    return {frames, wrecks, pickups, respawns};
}

TEST_CASE("combat, virtual time: a 20 s match with armed karts ends with matchOver on the client, its confirmed "
          "standings equal the server's, and wrecks and respawns are confirmed")
{
    LocalMatchConfig cfg = virtualMatch(8);
    cfg.matchSeconds = 20;
    cfg.armedKarts = true;
    cfg.scriptedKarts = true; // M3's armed scripted karts: --armed-karts implies --scripted-karts (M4 D13)
    cfg.autodrive = true;     // seat 0 taps fire every 60 ticks
    LocalMatch match(cfg);
    const Confirmed confirmed = playToTheEnd(match);
    // Deterministic: 2 wrecks, 8 pickups and 2 respawns in 1,317 frames (dev, 2026-12-07). Gated at 1 each.
    CHECK(confirmed.pickups >= 1);
    CHECK(confirmed.wrecks >= 1);
    CHECK(confirmed.respawns >= 1);
}

TEST_CASE("M6: --arena reaches the match's config (v1.1 P0-4: Lava Isle without it, and --arena proving-grounds "
          "still picks the handling field); the title's setup gives the arena, opponents, level, length and your look, "
          "over the launch options")
{
    kr::game::LaunchOptions options;
    CHECK(kr::game::matchConfigFrom(options).arena == kr::sim::ArenaId::LavaIsle);
    CHECK(kr::game::PracticeSetup{}.arena == kr::sim::ArenaId::LavaIsle); // the title's default too
    std::string error;
    const std::array<std::string_view, 3> args{"--practice", "--arena", "proving-grounds"};
    REQUIRE(kr::game::parseLaunchOptions(args, options, error) == kr::game::ParseStatus::Run);
    CHECK(kr::game::matchConfigFrom(options).arena == kr::sim::ArenaId::ProvingGrounds);
    options.arena = kr::sim::ArenaId::SkyDocks;
    CHECK(kr::game::matchConfigFrom(options).arena == kr::sim::ArenaId::SkyDocks);
    CHECK(kr::game::matchConfigFrom(options, 4).matchSeed == 4);

    options.fixedStep = true;
    const kr::game::PracticeSetup setup{
        .arena = kr::sim::ArenaId::LavaIsle, .karts = 3, .level = kr::sim::BotLevel::Hard, .matchSeconds = 120};
    const kr::game::KartLook mine{2, 1, 0, 0};
    const LocalMatchConfig cfg = kr::game::matchConfigFrom(options, setup, mine);
    CHECK(cfg.arena == kr::sim::ArenaId::LavaIsle);
    CHECK(cfg.karts == 3);
    CHECK(cfg.botLevel == kr::sim::BotLevel::Hard);
    CHECK(cfg.matchSeconds == 120);
    CHECK(cfg.virtualTime); // the rest from the options
    CHECK(cfg.matchSeed == 1);
    CHECK(cfg.looks[0] == mine);
    for (size_t seat = 1; seat < cfg.looks.size(); ++seat) {
        CHECK(cfg.looks[seat] == kr::game::KartLook{}); // the bots keep the default look (D23)
    }
}

TEST_CASE("M6, virtual time: practice on Lava Isle with 8 bots runs v1's rules on both ends and reaches tick 600 with "
          "0 resyncs, the karts on the island's spawns")
{
    LocalMatchConfig cfg = virtualMatch(8);
    cfg.arena = kr::sim::ArenaId::LavaIsle;
    LocalMatch match(cfg);
    const kr::sim::ArenaDef isle = kr::sim::arenaDef(kr::sim::ArenaId::LavaIsle);
    pump(match, 10);
    REQUIRE(match.client().synced()); // the Welcome check takes the arena: it is on both ends
    const kr::core::Vec3 start = match.client().predicted().karts[0].position;
    CHECK(std::hypot(start.x - isle.spawns[0].ground.x, start.z - isle.spawns[0].ground.z) < 0.5f);
    CHECK(match.client().rules().lootWeights == kr::sim::kV1LootWeights); // D16, review I6
    REQUIRE(match.serverState() != nullptr);
    while (match.serverState()->tick < 600) { // the client predicts a few ticks ahead of it
        match.pump();
    }
    CHECK(match.client().synced());
    CHECK(match.client().stats().resyncs == 0);
    int active = 0;
    for (const kr::sim::KartState& k : match.client().predicted().karts) {
        active += k.active != 0 ? 1 : 0;
    }
    CHECK(active == 8);
}

TEST_CASE("M4 D13: --bot-skill and --scripted-karts reach the match's config; bots at normal by default")
{
    kr::game::LaunchOptions options;
    LocalMatchConfig cfg = kr::game::matchConfigFrom(options);
    CHECK(cfg.botLevel == kr::sim::BotLevel::Normal);
    CHECK_FALSE(cfg.scriptedKarts);
    CHECK(LocalMatchConfig{}.botLevel == kr::sim::BotLevel::Normal);
    CHECK_FALSE(LocalMatchConfig{}.scriptedKarts);
    options.botLevel = kr::sim::BotLevel::Hard;
    options.scriptedKarts = true;
    cfg = kr::game::matchConfigFrom(options);
    CHECK(cfg.botLevel == kr::sim::BotLevel::Hard);
    CHECK(cfg.scriptedKarts);
}

// Seats 1 to 7 of `cfg`'s match in virtual time, as the server has them, over `frames` pumps: the fastest planar speed
// each reached, and where each ended.
struct Opponents {
    std::array<float, kr::sim::kMaxKarts> topSpeed{};
    std::array<kr::core::Vec3, kr::sim::kMaxKarts> end{};
};

Opponents opponents(const LocalMatchConfig& cfg, int frames)
{
    LocalMatch match(cfg);
    Opponents o;
    for (int i = 0; i < frames; ++i) {
        match.pump();
        const kr::sim::WorldState* server = match.serverState();
        REQUIRE(server != nullptr);
        for (size_t seat = 1; seat < o.end.size(); ++seat) {
            const kr::sim::KartState& k = server->karts[seat];
            o.topSpeed[seat] = std::max(o.topSpeed[seat], std::hypot(k.velocity.x, k.velocity.z));
            o.end[seat] = k.position;
        }
    }
    return o;
}

TEST_CASE("M4 D13, virtual time: seats 1 to 7 are bots by default, each driving (above 1 m/s on the server) within "
          "5 s; --scripted-karts gives M3's karts instead, from the same seed, which end elsewhere")
{
    const LocalMatchConfig bots = virtualMatch(8);
    LocalMatchConfig scripted = bots;
    scripted.scriptedKarts = true;
    const Opponents b = opponents(bots, 300);
    const Opponents s = opponents(scripted, 300);
    for (size_t seat = 1; seat < kr::sim::kMaxKarts; ++seat) {
        CAPTURE(seat);
        CHECK(b.topSpeed[seat] > 1.0f);
        CHECK(length(b.end[seat] - s.end[seat]) > 0.5f);
    }
}

TEST_CASE("M4 FX1: one bot request for each of seats 1 .. karts - 1, at the level, marks every seat a bot but the "
          "player's seat 0")
{
    struct Seen {
        uint8_t seat, botMask;
        kr::sim::BotLevel level;
    };
    for (const auto& [karts, mask] : {std::pair{8, 0xFE}, std::pair{3, 0x06}}) {
        CAPTURE(karts);
        std::vector<Seen> seen;
        LocalMatchConfig cfg = virtualMatch(karts);
        cfg.botLevel = kr::sim::BotLevel::Easy;
        cfg.botFactory = [&seen, real = kr::bots::botFactory()](const kr::sim::BotRequest& r) {
            seen.push_back({r.seat, r.botMask, r.level});
            return real(r);
        };
        const LocalMatch match(cfg);
        REQUIRE(seen.size() == static_cast<size_t>(karts - 1));
        for (size_t i = 0; i < seen.size(); ++i) {
            CAPTURE(i);
            CHECK(seen[i].seat == i + 1);
            CHECK(seen[i].botMask == mask);
            CHECK(seen[i].level == kr::sim::BotLevel::Easy);
        }
    }
}

TEST_CASE("M4 FX1, virtual time: armedKarts alone gives M3's armed scripted karts, as with scriptedKarts, never bots")
{
    // LaunchOptions couples --armed-karts to --scripted-karts; a config built directly must still get armed karts.
    LocalMatchConfig armed = virtualMatch(8);
    armed.armedKarts = true;
    LocalMatchConfig scripted = armed;
    scripted.scriptedKarts = true;
    const Opponents a = opponents(armed, 300);
    const Opponents s = opponents(scripted, 300);
    for (size_t seat = 1; seat < kr::sim::kMaxKarts; ++seat) {
        CAPTURE(seat);
        CHECK(a.topSpeed[seat] > 1.0f);
        CHECK(a.end[seat] == s.end[seat]);
    }
}

TEST_CASE("M4 D13, virtual time: the level reaches the bots: easy and hard bots from the same seed drive differently")
{
    LocalMatchConfig easy = virtualMatch(8);
    easy.botLevel = kr::sim::BotLevel::Easy;
    LocalMatchConfig hard = easy;
    hard.botLevel = kr::sim::BotLevel::Hard;
    const Opponents e = opponents(easy, 600);
    const Opponents h = opponents(hard, 600);
    float apart = 0.0f;
    for (size_t seat = 1; seat < kr::sim::kMaxKarts; ++seat) {
        apart = std::max(apart, length(e.end[seat] - h.end[seat]));
    }
    MESSAGE("easy and hard bots end up to ", apart, " m apart after 600 frames");
    CHECK(apart > 1.0f);
}

TEST_CASE("M4 D13, virtual time: a 20 s match against 7 bots ends with matchOver on the client, its confirmed "
          "standings equal the server's, and no owner-thread violation")
{
    LocalMatchConfig cfg = virtualMatch(8);
    cfg.matchSeconds = 20;
    cfg.autodrive = true; // seat 0 taps fire every 60 ticks
    LocalMatch match(cfg);
    playToTheEnd(match); // structural only: the bots' behaviour is gated in tests/bots (M4 Task 6)
    match.stop();
    CHECK(match.serverOwnerThreadViolations() == 0);
    CHECK(match.clientOwnerThreadViolations() == 0);
}
TEST_CASE("M5 Task 9, virtual time: online, a LocalMatch on the lobby's match transport has no server of its own, "
          "syncs in StartMatch's seat with onlineRules, plays to the end, and draws presented(), which is predicted() "
          "whenever no wreck is tentative")
{
    using kr::net::LobbyClient;
    kr::net::ManualClock clock;
    kr::net::LoopbackHub hub(clock);
    const std::unique_ptr<kr::net::Transport> serverEnd = hub.listen();
    const std::unique_ptr<kr::net::Transport> firstEnd = hub.connect(), ourEnd = hub.connect();
    kr::net::RoomConfig roomCfg; // dedicated, bots fill the empty seats
    roomCfg.settings.matchSeconds = 10;
    roomCfg.bots = kr::bots::botFactory();
    kr::net::Room room(roomCfg, *serverEnd, clock);
    LobbyClient first(*firstEnd, {"first", ""}, clock), ours(*ourEnd, {"ours", ""}, clock);
    std::unique_ptr<LocalMatch> match; // built on ours.matchTransport(), so it goes before `ours`

    int64_t frame = 0;
    const auto step = [&] { // one frame: the room (with its match and bots), then the lobby clients, then the match
        ++frame;
        clock.advanceUs(frame * 1'000'000 / kr::sim::kTickHz - clock.nowUs());
        {
            const kr::core::ScopedSimFpState fpState; // as LocalMatch pumps its own server
            room.pump();
        }
        first.pump();
        ours.pump();
        if (match != nullptr) {
            match->pump();
        }
    };
    // "first" takes slot 0 and leaves, so ours plays in seat 1 and the seat check means something.
    for (int i = 0; i < 30 && first.state() != LobbyClient::State::Lobby; ++i) {
        step();
    }
    for (int i = 0; i < 30 && ours.state() != LobbyClient::State::Lobby; ++i) {
        step();
    }
    REQUIRE(ours.state() == LobbyClient::State::Lobby);
    firstEnd->disconnect(0);
    ours.setReady(true); // the only human: the match starts at once (D6)
    std::optional<kr::net::StartMatch> start;
    for (int i = 0; i < 30 && !start; ++i) {
        step();
        start = ours.takeStart();
    }
    REQUIRE(start.has_value());
    CHECK(start->seat == 1);

    LocalMatchConfig cfg;
    cfg.online = &ours.matchTransport();
    cfg.onlineClock = &clock;
    cfg.start = *start;
    cfg.autodrive = true;
    match = std::make_unique<LocalMatch>(cfg);
    const kr::net::PredictedClient& client = match->client();
    CHECK(match->serverState() == nullptr); // the room's server is not ours to read
    CHECK(client.rules().combat == kr::net::onlineRules(*start).combat);
    CHECK(client.rules().matchTicks == start->matchTicks);

    bool synced = false, over = false;
    int held = 0, differing = 0;
    while (ours.state() == LobbyClient::State::Match && frame < 3'000) {
        step();
        synced = synced || client.synced();
        over = over || kr::sim::matchOver(client.predicted(), client.rules());
        bool tentative = false;
        for (uint8_t seat = 0; seat < kr::sim::kMaxKarts; ++seat) {
            tentative = tentative || client.ledger().tentativeWreckTick(seat).has_value();
        }
        held += tentative ? 1 : 0;
        differing += !tentative && &client.presented() != &client.predicted() ? 1 : 0;
    }
    MESSAGE("frames ", frame, ", frames with a tentative wreck ", held, ", corrections ", client.stats().corrections);
    CHECK(synced);
    CHECK(client.seat() == start->seat);
    CHECK(client.stats().resyncs == 0);
    CHECK_FALSE(client.rejected()); // the Welcome check (D5) took StartMatch's arena and rules
    CHECK(over);
    CHECK(differing == 0);
    CHECK(ours.state() == LobbyClient::State::Lobby); // ReturnToLobby: the owner destroys the match now
    CHECK(match->clientOwnerThreadViolations() == 0);
    match.reset();
}
} // TEST_SUITE("game/local-match")

TEST_SUITE("game/online") {
TEST_CASE("D7: the host's keys 1 to 5 cycle the arena, the length, bots on and off, their level and the most players, "
          "always to values the wire takes; any other key changes nothing")
{
    using kr::game::cycleSetting;
    using kr::net::LobbySettings;
    const LobbySettings s; // proving-grounds, 180 s, bots at normal, 8 players
    LobbySettings arena = s;
    for (size_t i = 0; i < kr::net::arenaTable().size(); ++i) { // every arena once, then the first again
        arena = cycleSetting(arena, 1);
        CHECK(kr::net::arenaForId(arena.arenaId).has_value());
    }
    CHECK(arena.arenaId == s.arenaId);
    CHECK(cycleSetting(s, 2).matchSeconds == 300);
    CHECK(cycleSetting(cycleSetting(s, 2), 2).matchSeconds == 120);
    LobbySettings odd; // --match-seconds 20: off the list, so the next is its first
    odd.matchSeconds = 20;
    CHECK(cycleSetting(odd, 2).matchSeconds == 120);
    CHECK_FALSE(cycleSetting(s, 3).bots);
    CHECK(cycleSetting(cycleSetting(s, 3), 3).bots);
    CHECK(cycleSetting(s, 4).botLevel == kr::sim::BotLevel::Hard);
    CHECK(cycleSetting(cycleSetting(s, 4), 4).botLevel == kr::sim::BotLevel::Easy);
    CHECK(cycleSetting(s, 5).maxPlayers == 1);
    CHECK(cycleSetting(cycleSetting(s, 5), 5).maxPlayers == 2);

    LobbySettings walked = s;
    for (int i = 0; i < 40; ++i) { // the wire refuses anything out of range, so each step must encode and decode
        walked = cycleSetting(walked, 1 + i % 5);
        std::array<uint8_t, kr::net::kMaxPacketPayload> buffer{};
        const size_t size = kr::net::encode(kr::net::SettingsMsg{walked}, buffer);
        kr::net::SettingsMsg back;
        CHECK(kr::net::decode(std::span<const uint8_t>(buffer).first(size), back));
    }
    const LobbySettings same = cycleSetting(s, 6);
    CHECK((same.arenaId == s.arenaId && same.matchSeconds == s.matchSeconds && same.bots == s.bots &&
           same.botLevel == s.botLevel && same.maxPlayers == s.maxPlayers));
}

TEST_CASE("M6 D17: each seat's look from the roster, a member's clamped to the catalogue; a bot's and an empty "
          "slot's the default, whatever their bytes")
{
    using kr::game::KartLook;
    using kr::net::LobbySlot;
    kr::net::LobbyState lobby;
    lobby.slots[0] = {LobbySlot::Kind::Human, true, true, {}, {9, 3, 2, 0}};      // the top of each slot
    lobby.slots[1] = {LobbySlot::Kind::Human, false, false, {}, {200, 4, 7, 55}}; // none the catalogue has
    lobby.slots[2] = {LobbySlot::Kind::Bot, false, false, {}, {1, 1, 1, 0}};      // a bot wears the default
    lobby.slots[3] = {LobbySlot::Kind::Empty, false, false, {}, {2, 2, 2, 0}};    // and so does an empty slot
    lobby.slots[4] = {LobbySlot::Kind::Human, false, false, {}, {1, 255, 2, 0}};  // one bad slot of three
    const std::array<KartLook, kr::sim::kMaxKarts> looks = kr::game::rosterLooks(lobby);
    CHECK(looks[0] == KartLook{9, 3, 2, 0});
    CHECK(looks[1] == KartLook{});
    CHECK(looks[2] == KartLook{});
    CHECK(looks[3] == KartLook{});
    CHECK(looks[4] == KartLook{1, 0, 2, 0});
    CHECK(looks[7] == KartLook{});
}

TEST_CASE("M6: Q at the results or the pause, or in the online screens, goes back to the title in a run that began "
          "there; with --practice, --host or --join, and in a scripted or --autodrive run, it quits")
{
    using kr::game::quitsToTitle;
    kr::game::LaunchOptions o;
    CHECK(quitsToTitle(o)); // the title is the default start
    o.seconds = 30;         // other options change nothing
    o.fixedStep = true;
    CHECK(quitsToTitle(o));
    for (const auto skip :
         {+[](kr::game::LaunchOptions& x) { x.practice = true; }, +[](kr::game::LaunchOptions& x) { x.host = true; },
          +[](kr::game::LaunchOptions& x) { x.join = true; }, +[](kr::game::LaunchOptions& x) { x.autodrive = true; },
          +[](kr::game::LaunchOptions& x) { x.script = "menu-smoke.txt"; }}) {
        kr::game::LaunchOptions x;
        skip(x);
        CHECK_FALSE(quitsToTitle(x));
    }
}
} // TEST_SUITE("game/online")

namespace {

using kr::game::CueKind;
using kr::game::MatchPhase;
using kr::sim::WorldState;

// Karts 0 to 2 in the match at full health, on a line along x; the rest empty.
WorldState threeKarts(kr::sim::Tick tick)
{
    WorldState w = kr::sim::emptyWorld(1);
    w.tick = tick;
    for (uint8_t s = 0; s < 3; ++s) {
        kr::sim::placeKart(w.karts[s], kr::sim::HandlingDef{},
                           kr::core::Vec3{10.0f * static_cast<float>(s), 0.6f, 0.0f}, 0.0f, 0.0f);
    }
    return w;
}

kr::sim::MatchRules combatRules(uint32_t matchTicks)
{
    kr::sim::MatchRules rules;
    rules.combat = true;
    rules.matchTicks = matchTicks;
    return rules;
}

std::array<kr::game::SeatPose, kr::sim::kMaxKarts> drawnOf(const WorldState& w)
{
    std::array<kr::game::SeatPose, kr::sim::kMaxKarts> drawn{};
    for (size_t s = 0; s < drawn.size(); ++s) {
        // Half a metre behind the predicted place, as a kart drawn a tick behind is.
        drawn[s] = {w.karts[s].active != 0, {w.karts[s].position - kr::core::Vec3{0.0f, 0.0f, 0.5f}, {}}};
    }
    return drawn;
}

} // namespace

TEST_SUITE("game/practice") {
TEST_CASE("the match's phases (D13): play until matchTicks, then the winner for 3 s, then the results; with combat "
          "off, always play")
{
    const kr::sim::MatchRules rules = combatRules(1200);
    WorldState w = kr::sim::emptyWorld(1);
    const std::vector<std::pair<kr::sim::Tick, MatchPhase>> cases{
        {0, MatchPhase::Playing},  {1199, MatchPhase::Playing}, {1200, MatchPhase::Ended},
        {1379, MatchPhase::Ended}, {1380, MatchPhase::Results}, {9000, MatchPhase::Results},
    };
    for (const auto& [tick, phase] : cases) {
        CAPTURE(tick);
        w.tick = tick;
        CHECK(kr::game::matchPhase(w, rules) == phase);
    }
    kr::sim::MatchRules off = rules;
    off.combat = false;
    CHECK(kr::game::matchPhase(w, off) == MatchPhase::Playing);
}

TEST_CASE("v1.1 P0-3: the arena's own music until 60 s are left, then the final minute's, through the winner's banner; "
          "the menu's at the results; with combat off, the arena's always")
{
    using kr::game::MusicTrack;
    using kr::sim::ArenaId;
    constexpr uint32_t ticks = 180 * kr::sim::kTickHz;
    const kr::sim::MatchRules rules = combatRules(ticks);
    WorldState w = kr::sim::emptyWorld(1);
    const std::vector<std::pair<kr::sim::Tick, MusicTrack>> cases{
        {0, MusicTrack::Arena3},
        {ticks - 60 * kr::sim::kTickHz - 1, MusicTrack::Arena3},
        {ticks - 60 * kr::sim::kTickHz, MusicTrack::FinalMinute}, // 1:00 on the clock
        {ticks - 1, MusicTrack::FinalMinute},
        {ticks + kr::game::kWinnerTicks - 1, MusicTrack::FinalMinute},
        {ticks + kr::game::kWinnerTicks, MusicTrack::Menu},
    };
    for (const auto& [tick, music] : cases) {
        CAPTURE(tick);
        w.tick = tick;
        CHECK(kr::game::matchMusic(ArenaId::LavaIsle, w, rules) == music);
    }
    w.tick = 0;
    CHECK(kr::game::matchMusic(ArenaId::ProvingGrounds, w, rules) == MusicTrack::Arena1);
    CHECK(kr::game::matchMusic(ArenaId::SkyDocks, w, rules) == MusicTrack::Arena2);
    CHECK(kr::game::matchMusic(ArenaId::SkyDocks, w, combatRules(30 * kr::sim::kTickHz)) ==
          MusicTrack::FinalMinute); // a match of a minute or less is all final minute
    kr::sim::MatchRules off = rules;
    off.combat = false;
    w.tick = ticks - 10;
    CHECK(kr::game::matchMusic(ArenaId::LavaIsle, w, off) == MusicTrack::Arena3);
}

TEST_CASE("each cue's particles and sound")
{
    using kr::game::Burst;
    using kr::game::SfxId;
    struct Want {
        CueKind kind;
        std::optional<Burst> burst;
        std::optional<SfxId> sound;
    };
    const std::vector<Want> table{
        {CueKind::Explosion, Burst::Explosion, SfxId::Explosion},
        {CueKind::MineBlast, Burst::MineBlast, SfxId::MineBlast},
        {CueKind::Wreck, Burst::Wreck, SfxId::Wreck},
        {CueKind::Pickup, Burst::Pickup, SfxId::Pickup},
        {CueKind::HitSpark, Burst::HitSpark, SfxId::Hit},
        {CueKind::Tracer, std::nullopt, SfxId::StingerRound}, // drawn as a tracer
        {CueKind::Respawn, Burst::Respawn, SfxId::Respawn},
        {CueKind::SpikeOn, Burst::SpikeOn, SfxId::SpikeOn},
        {CueKind::Fade, std::nullopt, std::nullopt}, // fades its event's bursts instead
        {CueKind::Launch, std::nullopt, SfxId::RocketLaunch},
        {CueKind::Drop, std::nullopt, SfxId::MineDrop},
        // M6 (Task 19)
        {CueKind::ShellLob, std::nullopt, SfxId::ShellLob},
        {CueKind::ShellBlast, Burst::ShellBlast, SfxId::ShellBlast},
        {CueKind::FrostShot, std::nullopt, SfxId::FrostShot},
        {CueKind::FrostHit, Burst::FrostHit, std::nullopt}, // the Freeze, or the hit spark, makes its sound
        {CueKind::Freeze, std::nullopt, SfxId::Freeze},
        {CueKind::Shatter, Burst::Shatter, SfxId::Shatter},
        {CueKind::OverdriveOn, Burst::OverdriveOn, SfxId::OverdriveOn},
        {CueKind::SentryDeploy, Burst::SentryDeploy, SfxId::SentryDeploy},
        {CueKind::SentryTracer, std::nullopt, SfxId::SentryRound}, // drawn as a tracer
        {CueKind::PadLaunch, Burst::PadLaunch, SfxId::PadLaunch},
        {CueKind::Teleport, Burst::Teleport, SfxId::Teleport},
        {CueKind::LavaSink, Burst::LavaSplash, SfxId::LavaHiss},
    };
    for (const Want& want : table) {
        CAPTURE(static_cast<int>(want.kind));
        const kr::game::CueEffect effect = kr::game::cueEffect(want.kind);
        CHECK(effect.burst == want.burst);
        CHECK(effect.sound == want.sound);
    }
}

TEST_CASE("a burst's seed comes from its event, so the Cancel's Fade finds the Play's burst and no other")
{
    const kr::sim::SimEvent wreck{100, kr::sim::EventKind::KartWrecked, 3, 0, 2, 0};
    kr::sim::SimEvent other = wreck;
    other.seatA = 4;
    CHECK(kr::game::eventSeed(wreck) == kr::game::eventSeed(kr::sim::SimEvent{wreck}));
    CHECK(kr::game::eventSeed(wreck) != kr::game::eventSeed(other));

    kr::game::ParticleSystem particles;
    particles.emit(kr::game::Burst::Wreck, {}, kr::game::eventSeed(wreck));
    particles.emit(kr::game::Burst::Wreck, {}, kr::game::eventSeed(other));
    particles.fade(kr::game::eventSeed(wreck));
    particles.update(0.25f);
    REQUIRE_FALSE(particles.particles().empty());
    for (const kr::game::Particle& p : particles.particles()) {
        CHECK(p.seed == kr::game::eventSeed(other));
    }
}

TEST_CASE("play again (D13): Enter going down at the results, but never Alt + Enter, also when Alt is let go before "
          "Enter (review M1)")
{
    struct Keys {
        bool enter, alt;
    };
    // The plays-again over a run of frames at the results, with the previous frame's Enter threaded as the screen
    // threads it.
    const auto plays = [](std::initializer_list<Keys> frames) {
        int n = 0;
        bool enterWas = false;
        for (const Keys& k : frames) {
            n += kr::game::playAgainPressed(true, k.enter, enterWas, k.alt) ? 1 : 0;
            enterWas = k.enter;
        }
        return n;
    };
    CHECK(plays({{false, false}, {true, false}, {true, false}, {false, false}}) == 1); // a press, held, let go
    CHECK(plays({{false, true}, {true, true}, {true, false}, {false, false}}) == 0);   // Alt + Enter, Alt up first
    CHECK(plays({{true, true}, {false, true}, {false, false}}) == 0);                  // Alt + Enter, Enter up first
    CHECK(plays({{true, true}, {true, false}, {false, false}, {true, false}}) == 1);   // then a real Enter
    CHECK(plays({{true, false}, {false, false}, {true, false}}) == 2);
    CHECK_FALSE(kr::game::playAgainPressed(false, true, false, false)); // only at the results
}

TEST_CASE("the camera follows you, your confirmed killer while you are wrecked, and the winner once the match is over")
{
    using kr::game::cameraSeat;
    const std::vector<kr::sim::StandingRow> rows{{5, 1, 4, 0}, {0, 2, 2, 1}};
    CHECK(cameraSeat(MatchPhase::Playing, 0, std::nullopt, rows) == 0);
    CHECK(cameraSeat(MatchPhase::Playing, 0, uint8_t{3}, rows) == 3);
    CHECK(cameraSeat(MatchPhase::Ended, 0, uint8_t{3}, rows) == 5);
    CHECK(cameraSeat(MatchPhase::Results, 0, std::nullopt, rows) == 5);
    CHECK(cameraSeat(MatchPhase::Ended, 0, std::nullopt, {}) == 0);
}

TEST_CASE("the match HUD's model: yours from the predicted state, the standings from the confirmed block, the rest "
          "from the feed")
{
    const kr::sim::MatchRules rules = combatRules(1200);
    WorldState w = threeKarts(600);
    kr::sim::KartState& own = w.karts[0];
    own.health = 64;
    own.weapon = static_cast<uint8_t>(kr::sim::WeaponKind::TriRockets);
    own.ammo = 2;
    own.weaponCooldown = 7;
    w.karts[2].health = 20;
    kr::sim::MatchState confirmed{};
    confirmed.seats[1].score = 3;
    confirmed.seats[0].score = 1;
    w.match.seats[0].score = 9; // the predicted block's: the HUD must not read it

    // You wrecked kart 3 with rockets, confirmed.
    kr::game::MatchFeed feed;
    const std::vector<kr::net::LedgerAction> actions{
        {kr::net::LedgerActionKind::Confirm, {590, kr::sim::EventKind::KartWrecked, 2, 0, 2, 0}}};
    feed.update(600, actions, w, 0, 1.0f / 60.0f);

    const auto drawn = drawnOf(w);
    kr::game::HudModel m = kr::game::matchHud(w, confirmed, rules, 0, feed, drawn);
    CHECK(m.match);
    CHECK(m.ownSeat == 0);
    CHECK(m.health == 64);
    CHECK(m.ticksLeft == 600);
    REQUIRE(m.standings.size() == 3);
    CHECK(m.standings[0].seat == 1);
    CHECK(m.standings[0].score == 3);
    CHECK(m.standings[1].seat == 0);
    CHECK(m.standings[1].score == 1);
    CHECK(m.weapon == kr::sim::WeaponKind::TriRockets);
    CHECK(m.ammo == 2);
    CHECK(m.weaponCooldown == 7);
    REQUIRE(m.killFeed.size() == 1);
    CHECK(m.killFeed[0] == "YOU \xC2\xB7 ROCKETS \xC2\xB7 KART 3");
    CHECK(m.banner.empty());
    REQUIRE(m.tags.size() == 2); // every other kart in the match, at its drawn place
    CHECK(m.tags[0].seat == 1);
    CHECK(m.tags[1].seat == 2);
    CHECK(m.tags[1].health == 20);
    CHECK(m.tags[1].position.z == drawn[2].pose.position.z);
    CHECK_FALSE(m.wrecked);
    CHECK_FALSE(m.results);

    // Wrecked by kart 2, confirmed: the middle message and the killer.
    own.life = kr::sim::LifeState::Wrecked;
    own.health = 0;
    own.respawnTicks = 90;
    const std::vector<kr::net::LedgerAction> killed{
        {kr::net::LedgerActionKind::Confirm, {605, kr::sim::EventKind::KartWrecked, 0, 1, 1, 0}}};
    w.tick = 610;
    feed.update(610, killed, w, 0, 1.0f / 60.0f);
    m = kr::game::matchHud(w, confirmed, rules, 0, feed, drawn);
    CHECK(m.wrecked);
    CHECK(m.killer == std::optional<uint8_t>{1});
    CHECK(m.respawnTicks == 90);

    // The end: no time left, the winner's banner and no wreck message; the results 3 s later.
    w.tick = 1200;
    m = kr::game::matchHud(w, confirmed, rules, 0, feed, drawn);
    CHECK(m.ticksLeft == 0);
    CHECK(m.banner == "KART 2 WINS");
    CHECK_FALSE(m.wrecked);
    CHECK_FALSE(m.results);
    w.tick = 1380;
    m = kr::game::matchHud(w, confirmed, rules, 0, feed, drawn);
    CHECK(m.results);
    confirmed.seats[0].score = 5;
    CHECK(kr::game::matchHud(w, confirmed, rules, 0, feed, drawn).banner == "YOU WIN");
    confirmed.seats[1].score = 5; // the same score and deaths: a shared first place
    CHECK(kr::game::matchHud(w, confirmed, rules, 0, feed, drawn).banner == "DRAW");
}

TEST_CASE("M6: the engine voices: rate 0.6 at rest to 1.8 at top speed, your own throttle adds load, and a wrecked "
          "or empty seat is silent")
{
    kr::sim::KartState k{};
    k.active = 1;
    k.life = kr::sim::LifeState::Driving;
    const kr::game::SfxMix near{0.25f, 0.8f};
    const float top = 20.0f;
    kr::game::EngineVoice v = kr::game::engineVoice(k, top, near, std::nullopt);
    CHECK(v.rate == doctest::Approx(0.6f));
    CHECK(v.pan == doctest::Approx(0.25f));
    CHECK(v.gain > 0.0f);
    k.velocity = {0.0f, 0.0f, -20.0f};
    CHECK(kr::game::engineVoice(k, top, near, std::nullopt).rate == doctest::Approx(1.8f));
    k.velocity = {0.0f, 0.0f, 10.0f};
    CHECK(kr::game::engineVoice(k, top, near, std::nullopt).rate == doctest::Approx(1.2f));

    const kr::game::EngineVoice idle = kr::game::engineVoice(k, top, near, int8_t{0});
    const kr::game::EngineVoice loaded = kr::game::engineVoice(k, top, near, int8_t{127});
    CHECK(loaded.gain > idle.gain);
    CHECK(loaded.rate > idle.rate);
    CHECK(loaded.gain <= 1.0f);

    k.life = kr::sim::LifeState::Wrecked;
    CHECK(kr::game::engineVoice(k, top, near, int8_t{127}).gain == 0.0f);
    k.life = kr::sim::LifeState::Driving;
    k.active = 0;
    CHECK(kr::game::engineVoice(k, top, near, std::nullopt).gain == 0.0f);
}

TEST_CASE("M6: the match's result for XP (D22): finished, your kills, and a win for a first place, shared or not")
{
    const std::vector<kr::sim::StandingRow> alone{{0, 1, 5, 0}, {3, 2, 2, 1}};
    const std::vector<kr::sim::StandingRow> shared{{2, 1, 4, 0}, {0, 1, 4, 2}, {5, 3, 0, 4}};
    const std::vector<kr::sim::StandingRow> behind{{4, 1, 9, 0}, {0, 2, 3, 1}};
    for (const auto& [rows, won] : {std::pair{alone, true}, std::pair{shared, true}, std::pair{behind, false}}) {
        const kr::game::MatchResult r = kr::game::matchResult(rows, 0, 3);
        CHECK(r.finished);
        CHECK(r.kills == 3);
        CHECK(r.won == won);
    }
    CHECK_FALSE(kr::game::matchResult({}, 0, 0).won);
}
} // TEST_SUITE("game/practice")
