// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Practice's local match in virtual time (--fixed-step): the server pumped inline on this thread, one tick per frame.
// The real-time half, with the server on its own thread, is LocalMatchRealtimeTest.cpp. Also the skeleton's keyboard
// path into the match: the keys to levels and actions (the placeholder that Task 2 completes), Input's virtual keys,
// and the script commands that press them.
#include "game/app/LocalMatch.hpp"

#include "core/FpEnv.hpp"
#include "core/Vec3.hpp"
#include "game/app/Automation.hpp"
#include "game/app/Input.hpp"
#include "game/app/InputMap.hpp"
#include "game/app/LaunchOptions.hpp"
#include "net/client/PredictedClient.hpp"
#include "sim/SimTypes.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <initializer_list>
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
          "pumps; seat 1 is a server-side scripted kart")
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
