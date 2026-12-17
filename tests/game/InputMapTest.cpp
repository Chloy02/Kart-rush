// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The keyboard and the gamepad mapped to InputCmd and to actions (Task 2): the levels, the deadzones, the actions, and
// the steer's sign through the real simulation. Headless: the mapping reads a DeviceState, not raylib.
#include "game/app/InputMap.hpp"

#include "core/FpEnv.hpp"
#include "core/Vec3.hpp"
#include "game/save/Settings.hpp"
#include "net/model/InputPipeline.hpp"
#include "sim/Events.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <initializer_list>
#include <utility>

using kr::game::Action;
using kr::game::Bindable;
using kr::game::Bindings;
using kr::game::DeviceState;
using kr::game::Key;
using kr::game::KeyCode;
using kr::game::PadButton;
using kr::sim::InputCmd;

namespace {

DeviceState holding(std::initializer_list<Key> keys)
{
    DeviceState d;
    for (const Key k : keys) {
        d.keys[static_cast<size_t>(k)] = true;
    }
    return d;
}

// A connected pad with the left stick at `x` and the triggers at `lt` and `rt` (raylib's axes: -1 released).
DeviceState pad(float x, float lt = -1.0f, float rt = -1.0f)
{
    DeviceState d;
    d.padConnected = true;
    d.padLeftX = x;
    d.padLeftTrigger = lt;
    d.padRightTrigger = rt;
    return d;
}

// raylib's key codes, written out because tests may not include raylib (rule P6).
constexpr KeyCode kKeyI = 73, kKeyO = 79, kKeyP = 80, kKeyW = 87, kKeyEscape = 256, kKeyUp = 265;

// The raylib codes held, as Input fills DeviceState::keyCodes.
DeviceState codes(std::initializer_list<KeyCode> held)
{
    DeviceState d;
    for (const KeyCode k : held) {
        d.keyCodes.set(static_cast<size_t>(k));
    }
    return d;
}

size_t slot(Bindable b)
{
    return static_cast<size_t>(b);
}

DeviceState padButton(PadButton b, bool connected = true)
{
    DeviceState d;
    d.padConnected = connected;
    d.padButtons[static_cast<size_t>(b)] = true;
    return d;
}

// Seat 0 at its spawn, yaw 0, 10 m/s, driven 90 ticks on `held`: how far its x moved.
float xMovedDriving(const DeviceState& held)
{
    const kr::core::ScopedSimFpState fpState;
    const kr::sim::HandlingDef h;
    kr::sim::Simulation sim(kr::test::provingGroundsWorld(), h);
    kr::core::Vec3 at = kr::sim::provingGrounds().spawns[0].ground;
    at.y += kr::sim::rideHeight(h);
    kr::sim::placeKart(sim.state().karts[0], h, at, 0.0f, 10.0f);
    std::array<InputCmd, kr::sim::kMaxKarts> inputs{};
    inputs[0] = kr::game::mapDrive(held);
    kr::sim::EventBuffer events;
    for (int t = 0; t < 90; ++t) {
        events.clear();
        sim.advance(inputs, events);
    }
    REQUIRE(sim.state().karts[0].active == 1);
    return sim.state().karts[0].position.x - at.x;
}

} // namespace

TEST_SUITE("game/input-map") {
TEST_CASE("keyboard: nothing held is neutral; W, S, A, D and the arrows are full levels; opposites cancel")
{
    CHECK(kr::game::mapDrive(DeviceState{}) == InputCmd{0, 0, 0, 0});
    struct Row {
        std::initializer_list<Key> keys;
        InputCmd want; // steer, throttle, buttons, charge
    };
    const Row rows[] = {
        {{Key::W}, {0, 127, 0, 0}},
        {{Key::Up}, {0, 127, 0, 0}},
        {{Key::S}, {0, -127, 0, 0}},
        {{Key::Down}, {0, -127, 0, 0}},
        {{Key::W, Key::S}, {0, 0, 0, 0}},
        {{Key::Up, Key::S}, {0, 0, 0, 0}},
        {{Key::A}, {127, 0, 0, 0}},
        {{Key::Left}, {127, 0, 0, 0}},
        {{Key::D}, {-127, 0, 0, 0}},
        {{Key::Right}, {-127, 0, 0, 0}},
        {{Key::A, Key::D}, {0, 0, 0, 0}},
        {{Key::Left, Key::D}, {0, 0, 0, 0}},
        {{Key::W, Key::D}, {-127, 127, 0, 0}},
        {{Key::Enter, Key::Escape}, {0, 0, 0, 0}}, // Space is fire since M3: its own case below
    };
    for (const Row& r : rows) {
        CAPTURE(static_cast<int>(*r.keys.begin()));
        CHECK(kr::game::mapDrive(holding(r.keys)) == r.want);
    }
}

TEST_CASE("gamepad stick: a 0.15 deadzone, rescaled, with left (negative x) steering positive")
{
    CHECK(kr::game::mapDrive(pad(0.10f)).steer == 0);
    CHECK(kr::game::mapDrive(pad(-0.10f)).steer == 0);
    CHECK(kr::game::mapDrive(pad(1.0f)).steer == -127);
    CHECK(kr::game::mapDrive(pad(-1.0f)).steer == 127);
    CHECK(kr::game::mapDrive(pad(-0.66f)).steer == 76);
    CHECK(kr::game::mapDrive(pad(0.66f)).steer == -76);
    CHECK(kr::game::mapDrive(pad(-0.66f)).throttle == 0);
}

TEST_CASE("gamepad stick and keyboard add, then clamp")
{
    DeviceState d = pad(-0.66f); // +76
    d.keys[static_cast<size_t>(Key::A)] = true;
    CHECK(kr::game::mapDrive(d).steer == 127);
    d.keys[static_cast<size_t>(Key::A)] = false;
    d.keys[static_cast<size_t>(Key::D)] = true; // -127 + 76
    CHECK(kr::game::mapDrive(d).steer == -51);
}

TEST_CASE("gamepad triggers: RT throttles, LT brakes, from the axis alone, with no jump above half travel")
{
    CHECK(kr::game::mapDrive(pad(0.0f, -1.0f, 1.0f)).throttle == 127);
    CHECK(kr::game::mapDrive(pad(0.0f, -1.0f, -1.0f)).throttle == 0);
    CHECK(kr::game::mapDrive(pad(0.0f, 1.0f, -1.0f)).throttle == -127);
    CHECK(kr::game::mapDrive(pad(0.0f, -1.0f, 0.0f)).throttle == 58); // half travel is not full throttle
    CHECK(kr::game::mapDrive(pad(0.0f, -1.0f, 0.2f)).throttle > 58);

    DeviceState both = pad(0.0f, 1.0f, -1.0f); // LT fully pressed against W
    both.keys[static_cast<size_t>(Key::W)] = true;
    CHECK(kr::game::mapDrive(both).throttle == 0);

    // RT travels the whole range in small steps: never down, and no step of more than 3 levels (a 55% button would
    // jump by 127 at 0.1).
    int last = 0;
    for (int i = 0; i <= 200; ++i) {
        const int t = kr::game::mapDrive(pad(0.0f, -1.0f, -1.0f + 0.01f * static_cast<float>(i))).throttle;
        CAPTURE(i);
        CHECK(t >= last);
        CHECK(t - last <= 3);
        last = t;
    }
    CHECK(last == 127);
}

TEST_CASE("a gamepad that is not connected contributes nothing, whatever its fields hold")
{
    DeviceState d = pad(-1.0f, 1.0f, 1.0f);
    d.padButtons.fill(true);
    d.padConnected = false;
    CHECK(kr::game::mapDrive(d) == InputCmd{});
    CHECK_FALSE(kr::game::actionHeld(d, Action::Pause));
    CHECK_FALSE(kr::game::actionHeld(padButton(PadButton::Start, false), Action::Pause));
}

TEST_CASE("every mapped command is canonical, with no fire bit and no charge")
{
    for (const float x : {-1.0f, -0.5f, 0.0f, 0.3f, 1.0f}) {
        for (const float trigger : {-1.0f, 0.0f, 1.0f}) {
            for (const bool keys : {false, true}) {
                DeviceState d = pad(x, trigger, -trigger);
                d.keys[static_cast<size_t>(Key::W)] = keys;
                d.keys[static_cast<size_t>(Key::A)] = keys;
                const InputCmd r = kr::game::mapDrive(d);
                CHECK(r.buttons == 0);
                CHECK(r.charge == 0);
                CHECK(kr::net::canonicalInput(r) == r);
            }
        }
    }
}

TEST_CASE("fire: Space, pad A and pad RB each give kFireHeld, and nothing else changes (M3 D24)")
{
    using kr::sim::kFireHeld;
    const InputCmd fire{0, 0, kFireHeld, 0};
    CHECK(kr::game::mapDrive(holding({Key::Space})) == fire);
    CHECK(kr::game::mapDrive(padButton(PadButton::FaceDown)) == fire);
    CHECK(kr::game::mapDrive(padButton(PadButton::RightBumper)) == fire);
    CHECK(kr::game::mapDrive(holding({Key::W, Key::D, Key::Space})) == InputCmd{-127, 127, kFireHeld, 0});
    CHECK(kr::game::mapDrive(padButton(PadButton::Start)) == InputCmd{});
    CHECK(kr::game::mapDrive(padButton(PadButton::FaceDown, false)) == InputCmd{});
    CHECK(kr::game::mapDrive(padButton(PadButton::RightBumper, false)) == InputCmd{});
    CHECK(kr::net::canonicalInput(kr::game::mapDrive(holding({Key::Space}))) == fire);
}

TEST_CASE("actions: Esc, P and the pad's Start pause; Q quits; F11 and Alt + Enter go fullscreen; F12 screenshots")
{
    using kr::game::actionHeld;
    CHECK(actionHeld(holding({Key::Escape}), Action::Pause));
    CHECK(actionHeld(holding({Key::P}), Action::Pause));
    CHECK(actionHeld(padButton(PadButton::Start), Action::Pause));
    CHECK_FALSE(actionHeld(padButton(PadButton::FaceDown), Action::Pause));
    CHECK_FALSE(actionHeld(padButton(PadButton::RightBumper), Action::Pause));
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
        CHECK_FALSE(actionHeld(DeviceState{}, a));
    }
}

TEST_CASE("M6 D20: mapDrive with bindings drives on the bound keys, and a key no longer bound does nothing")
{
    using kr::game::mapDrive;
    Bindings b = kr::game::defaultBindings();
    b.keys[slot(Bindable::Throttle)] = {kKeyI, 0}; // I instead of W, and no second key
    CHECK(mapDrive(codes({kKeyI}), b) == InputCmd{0, 127, 0, 0});
    CHECK(mapDrive(codes({kKeyW}), b) == InputCmd{});
    CHECK(mapDrive(codes({kKeyUp}), b) == InputCmd{});
    CHECK(mapDrive(pad(0.0f, -1.0f, 1.0f), b) == InputCmd{0, 127, 0, 0}); // the pad is shown, not rebound
    // The old mapping reads Key alone, unchanged.
    CHECK(mapDrive(holding({Key::W})) == InputCmd{0, 127, 0, 0});
    CHECK(mapDrive(codes({kKeyI})) == InputCmd{});
}

TEST_CASE("M6 D20: with the default bindings, mapDrive(d, bindings) is mapDrive(d), key by key and with the pad")
{
    // Key's raylib codes, which Input mirrors into keyCodes.
    const std::array<std::pair<Key, KeyCode>, 9> keys{{{Key::W, 87},
                                                       {Key::A, 65},
                                                       {Key::S, 83},
                                                       {Key::D, 68},
                                                       {Key::Up, 265},
                                                       {Key::Down, 264},
                                                       {Key::Left, 263},
                                                       {Key::Right, 262},
                                                       {Key::Space, 32}}};
    const Bindings defaults = kr::game::defaultBindings();
    for (const auto& [key, code] : keys) {
        CAPTURE(code);
        DeviceState d = holding({key});
        d.keyCodes.set(static_cast<size_t>(code));
        CHECK(kr::game::mapDrive(d, defaults) == kr::game::mapDrive(d));
        CHECK(kr::game::mapDrive(d, defaults) != InputCmd{});
    }
    const DeviceState p = pad(0.6f, -1.0f, 0.5f);
    CHECK(kr::game::mapDrive(p, defaults) == kr::game::mapDrive(p));
}

TEST_CASE("M6 D20: Pause follows its binding, the pad's Start still pauses, and the other actions are unchanged")
{
    using kr::game::actionHeld;
    Bindings b = kr::game::defaultBindings();
    b.keys[slot(Bindable::Pause)] = {kKeyEscape, kKeyO};
    CHECK(actionHeld(codes({kKeyO}), Action::Pause, b));
    CHECK(actionHeld(codes({kKeyEscape}), Action::Pause, b));
    CHECK_FALSE(actionHeld(codes({kKeyP}), Action::Pause, b));
    CHECK(actionHeld(padButton(PadButton::Start), Action::Pause, b));
    CHECK(actionHeld(holding({Key::Q}), Action::Quit, b));
    CHECK(actionHeld(holding({Key::F11}), Action::Fullscreen, b));
    CHECK_FALSE(actionHeld(DeviceState{}, Action::Pause, b));
}

TEST_CASE("menu select is Enter, keypad Enter, Space or pad A; back is Esc, Backspace, right-click or pad B; move is "
          "arrows, WASD, d-pad or stick")
{
    using kr::game::actionHeld;
    const std::pair<Key, Action> keys[] = {
        {Key::Up, Action::MenuUp},          {Key::W, Action::MenuUp},         {Key::Down, Action::MenuDown},
        {Key::S, Action::MenuDown},         {Key::Left, Action::MenuLeft},    {Key::A, Action::MenuLeft},
        {Key::Right, Action::MenuRight},    {Key::D, Action::MenuRight},      {Key::Enter, Action::MenuSelect},
        {Key::KpEnter, Action::MenuSelect}, {Key::Space, Action::MenuSelect}, {Key::Escape, Action::MenuBack},
        {Key::Backspace, Action::MenuBack},
    };
    for (const auto& [key, action] : keys) {
        CAPTURE(static_cast<int>(key));
        CHECK(actionHeld(holding({key}), action));
    }
    // Alt + Enter is fullscreen, on either Enter.
    CHECK_FALSE(actionHeld(holding({Key::LeftAlt, Key::Enter}), Action::MenuSelect));
    CHECK_FALSE(actionHeld(holding({Key::RightAlt, Key::KpEnter}), Action::MenuSelect));
    DeviceState right;
    right.mouseRight = true;
    CHECK(actionHeld(right, Action::MenuBack));
    for (const Action a : {Action::MenuUp, Action::MenuDown, Action::MenuLeft, Action::MenuRight, Action::MenuSelect,
                           Action::MenuBack}) {
        CHECK_FALSE(actionHeld(holding({Key::P, Key::Q, Key::F12}), a));
        CHECK_FALSE(actionHeld(DeviceState{}, a));
    }

    CHECK(actionHeld(padButton(PadButton::FaceDown), Action::MenuSelect));
    CHECK(actionHeld(padButton(PadButton::FaceRight), Action::MenuBack));
    CHECK(actionHeld(padButton(PadButton::DpadUp), Action::MenuUp));
    CHECK(actionHeld(padButton(PadButton::DpadDown), Action::MenuDown));
    CHECK(actionHeld(padButton(PadButton::DpadLeft), Action::MenuLeft));
    CHECK(actionHeld(padButton(PadButton::DpadRight), Action::MenuRight));
    CHECK_FALSE(actionHeld(padButton(PadButton::FaceRight, false), Action::MenuBack));

    // The stick past half its travel; raylib's y is negative upwards.
    CHECK(actionHeld(pad(-0.8f), Action::MenuLeft));
    CHECK(actionHeld(pad(0.8f), Action::MenuRight));
    CHECK_FALSE(actionHeld(pad(0.3f), Action::MenuRight));
    DeviceState up = pad(0.0f);
    up.padLeftY = -0.8f;
    CHECK(actionHeld(up, Action::MenuUp));
    up.padLeftY = 0.8f;
    CHECK(actionHeld(up, Action::MenuDown));
    up.padConnected = false;
    CHECK_FALSE(actionHeld(up, Action::MenuDown));
}

TEST_CASE("v1.2: in a text field, select is Enter, keypad Enter or pad A and back is Esc, right-click or pad B; Space "
          "and Backspace are neither, alone or with Shift, a letter or Enter in the same frame (review I2)")
{
    using kr::game::actionHeld;
    constexpr KeyCode kKeyLeftShift = 340;
    for (const Key enter : {Key::Enter, Key::KpEnter}) {
        CAPTURE(static_cast<int>(enter));
        CHECK(actionHeld(holding({enter}), Action::FieldSelect));
        CHECK(actionHeld(holding({Key::Space, enter}), Action::FieldSelect));         // Space and Enter in one frame
        CHECK_FALSE(actionHeld(holding({Key::LeftAlt, enter}), Action::FieldSelect)); // fullscreen
    }
    CHECK(actionHeld(padButton(PadButton::FaceDown), Action::FieldSelect));
    CHECK(actionHeld(holding({Key::Escape}), Action::FieldBack));
    CHECK(actionHeld(padButton(PadButton::FaceRight), Action::FieldBack));
    DeviceState right;
    right.mouseRight = true;
    CHECK(actionHeld(right, Action::FieldBack));

    DeviceState shiftSpace = holding({Key::Space});
    shiftSpace.keyCodes.set(kKeyLeftShift);
    for (const Action a : {Action::FieldSelect, Action::FieldBack}) {
        CHECK_FALSE(actionHeld(holding({Key::Space}), a));
        CHECK_FALSE(actionHeld(shiftSpace, a));
        CHECK_FALSE(actionHeld(holding({Key::Backspace}), a));
        CHECK_FALSE(actionHeld(holding({Key::Backspace, Key::A}), a)); // a letter and Backspace in one frame
        CHECK_FALSE(actionHeld(DeviceState{}, a));
    }
}

TEST_CASE("after a screen change a held fire is swallowed until it is released; the next press fires")
{
    using kr::game::swallowFire;
    using kr::sim::kFireHeld;
    const InputCmd held{0, 127, kFireHeld, 0}, up{0, 127, 0, 0};
    bool swallowing = true; // the screen just changed, Space still down from the menu's Start
    CHECK(swallowFire(held, swallowing) == up);
    CHECK(swallowing);
    CHECK(swallowFire(held, swallowing) == up); // held through the transition: still nothing
    CHECK(swallowFire(up, swallowing) == up);   // released
    CHECK_FALSE(swallowing);
    CHECK(swallowFire(held, swallowing) == held); // a fresh press fires
    CHECK(swallowFire(held, swallowing) == held); // and holds, as before
}

TEST_CASE("the last device used: a key, a mouse move or click is the keyboard; a pad button or the stick is the pad")
{
    using kr::game::Device;
    using kr::game::deviceUsed;
    const DeviceState none;
    CHECK_FALSE(deviceUsed(none, none).has_value());
    CHECK(deviceUsed(none, holding({Key::Down})) == Device::Keyboard);
    CHECK_FALSE(deviceUsed(holding({Key::Down}), holding({Key::Down})).has_value()); // held, not pressed
    DeviceState moved;
    moved.mouseMoved = true;
    CHECK(deviceUsed(none, moved) == Device::Keyboard);
    DeviceState click;
    click.mouseLeft = true;
    CHECK(deviceUsed(none, click) == Device::Keyboard);
    CHECK(deviceUsed(none, padButton(PadButton::FaceDown)) == Device::Gamepad);
    CHECK_FALSE(deviceUsed(none, padButton(PadButton::FaceDown, false)).has_value());
    CHECK(deviceUsed(pad(0.0f), pad(0.9f)) == Device::Gamepad);
    CHECK_FALSE(deviceUsed(pad(0.9f), pad(0.9f)).has_value()); // the stick held over, not moved past the deadzone
    CHECK_FALSE(deviceUsed(none, pad(0.2f)).has_value());      // a resting stick's drift is not a use
}

TEST_CASE("the steer's sign through the real simulation: D turns towards the camera's right (-x), A towards its left")
{
    CHECK(xMovedDriving(holding({Key::W, Key::D})) <= -1.0f);
    CHECK(xMovedDriving(holding({Key::W, Key::A})) >= 1.0f);
    CHECK(xMovedDriving(pad(1.0f, -1.0f, 1.0f)) <= -1.0f); // stick right
    CHECK(xMovedDriving(pad(-1.0f, -1.0f, 1.0f)) >= 1.0f); // stick left
}
} // TEST_SUITE("game/input-map")
