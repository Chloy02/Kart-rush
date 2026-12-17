// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/app/InputMap.hpp"

#include "game/save/Settings.hpp"

#include <algorithm>
#include <cmath>
#include <ranges>

namespace kr::game {

namespace {

constexpr size_t kKeyCount = static_cast<size_t>(Key::Count);

// In Key's order.
constexpr std::array<std::string_view, kKeyCount> kKeyNames{
    "w",      "a", "s", "d",       "up",       "down", "left", "right",   "space",    "enter",
    "escape", "p", "q", "leftalt", "rightalt", "f11",  "f12",  "kpenter", "backspace"};
static_assert(kKeyNames.back() == "backspace", "one name per Key, in Key's order");

bool held(const DeviceState& d, Key k)
{
    return d.keys[static_cast<size_t>(k)];
}

bool button(const DeviceState& d, PadButton b)
{
    return d.padConnected && d.padButtons[static_cast<size_t>(b)];
}

// Either of `action`'s bound keys is held (an unbound slot is 0).
bool bound(const DeviceState& d, const Bindings& b, Bindable action)
{
    const auto isHeld = [&d](KeyCode k) { return k > 0 && static_cast<size_t>(k) < kKeyCodes && d.keyCodes[k]; };
    const auto& keys = b.keys[static_cast<size_t>(action)];
    return isHeld(keys[0]) || isHeld(keys[1]);
}

// +1 for `plus` alone, -1 for `minus` alone, 0 for both or neither.
float level(bool plus, bool minus)
{
    return (plus ? 1.0f : 0.0f) - (minus ? 1.0f : 0.0f);
}

// HillRush's deadzones. A trigger axis runs -1 (released) to +1 (fully pressed), and a digital trigger reports -1 or
// +1: it is read from the axis alone, because raylib's trigger button fires at 55% of the travel (review I3).
float trigger(float axis)
{
    return std::max(0.0f, (axis + 1.0f) / 2.0f - 0.08f) / 0.92f;
}

constexpr float kStickMenu = 0.5f; // past half its travel, the stick moves the menu's focus

// The stick past kStickMenu on either axis.
bool stickPushed(const DeviceState& d)
{
    return d.padConnected && (std::fabs(d.padLeftX) > kStickMenu || std::fabs(d.padLeftY) > kStickMenu);
}

float stick(float x)
{
    return std::copysign(std::max(0.0f, std::fabs(x) - 0.15f) / 0.85f, x);
}

// A level, clamped to [-1, 1], as the wire's byte: [-127, 127], so canonical.
int8_t wire(float v)
{
    return static_cast<int8_t>(std::lround(127.0f * std::clamp(v, -1.0f, 1.0f)));
}

// The keyboard's levels and fire, however they were read, with the pad's added.
sim::InputCmd drive(const DeviceState& d, bool up, bool down, bool left, bool right, bool fireKey)
{
    float throttle = level(up, down);
    float steer = level(left, right);
    if (d.padConnected) {
        throttle += trigger(d.padRightTrigger) - trigger(d.padLeftTrigger);
        steer -= stick(d.padLeftX); // the sim's steer is positive to the left; the stick's x is positive to the right
    }
    const bool fire = fireKey || button(d, PadButton::FaceDown) || button(d, PadButton::RightBumper);
    sim::InputCmd cmd;
    cmd.throttle = wire(throttle);
    cmd.steer = wire(steer);
    cmd.buttons = fire ? sim::kFireHeld : 0;
    return cmd;
}

} // namespace

sim::InputCmd mapDrive(const DeviceState& d)
{
    return drive(d, held(d, Key::W) || held(d, Key::Up), held(d, Key::S) || held(d, Key::Down),
                 held(d, Key::A) || held(d, Key::Left), held(d, Key::D) || held(d, Key::Right), held(d, Key::Space));
}

sim::InputCmd mapDrive(const DeviceState& d, const Bindings& b)
{
    return drive(d, bound(d, b, Bindable::Throttle), bound(d, b, Bindable::Brake), bound(d, b, Bindable::SteerLeft),
                 bound(d, b, Bindable::SteerRight), bound(d, b, Bindable::Fire));
}

bool actionHeld(const DeviceState& d, Action a)
{
    const bool alt = held(d, Key::LeftAlt) || held(d, Key::RightAlt);
    const auto axis = [&d](float v) { return d.padConnected ? v : 0.0f; };
    switch (a) {
    case Action::Pause:
        return held(d, Key::Escape) || held(d, Key::P) || button(d, PadButton::Start);
    case Action::Quit:
        return held(d, Key::Q);
    case Action::Fullscreen:
        return held(d, Key::F11) || (alt && held(d, Key::Enter));
    case Action::Screenshot:
        return held(d, Key::F12);
    case Action::MenuUp:
        return held(d, Key::Up) || held(d, Key::W) || button(d, PadButton::DpadUp) || axis(d.padLeftY) < -kStickMenu;
    case Action::MenuDown:
        return held(d, Key::Down) || held(d, Key::S) || button(d, PadButton::DpadDown) || axis(d.padLeftY) > kStickMenu;
    case Action::MenuLeft:
        return held(d, Key::Left) || held(d, Key::A) || button(d, PadButton::DpadLeft) ||
               axis(d.padLeftX) < -kStickMenu;
    case Action::MenuRight:
        return held(d, Key::Right) || held(d, Key::D) || button(d, PadButton::DpadRight) ||
               axis(d.padLeftX) > kStickMenu;
    case Action::MenuSelect:
        return ((held(d, Key::Enter) || held(d, Key::KpEnter)) && !alt) || held(d, Key::Space) ||
               button(d, PadButton::FaceDown);
    case Action::MenuBack:
        return held(d, Key::Escape) || held(d, Key::Backspace) || d.mouseRight || button(d, PadButton::FaceRight);
    case Action::FieldSelect:
        return ((held(d, Key::Enter) || held(d, Key::KpEnter)) && !alt) || button(d, PadButton::FaceDown);
    case Action::FieldBack:
        return held(d, Key::Escape) || d.mouseRight || button(d, PadButton::FaceRight);
    case Action::Count:
        break;
    }
    return false;
}

bool actionHeld(const DeviceState& d, Action a, const Bindings& bindings)
{
    if (a == Action::Pause) {
        return bound(d, bindings, Bindable::Pause) || button(d, PadButton::Start);
    }
    return actionHeld(d, a);
}

sim::InputCmd swallowFire(sim::InputCmd cmd, bool& swallowing)
{
    if ((cmd.buttons & sim::kFireHeld) == 0) {
        swallowing = false;
    } else if (swallowing) {
        cmd.buttons = static_cast<uint8_t>(cmd.buttons & ~sim::kFireHeld);
    }
    return cmd;
}

std::optional<Device> deviceUsed(const DeviceState& before, const DeviceState& now)
{
    for (size_t b = 0; b < now.padButtons.size(); ++b) {
        if (button(now, static_cast<PadButton>(b)) && !button(before, static_cast<PadButton>(b))) {
            return Device::Gamepad;
        }
    }
    if (stickPushed(now) && !stickPushed(before)) {
        return Device::Gamepad;
    }
    const bool keyDown = (now.keyCodes & ~before.keyCodes).any() ||
                         std::ranges::any_of(std::views::iota(size_t{0}, kKeyCount),
                                             [&](size_t k) { return now.keys[k] && !before.keys[k]; });
    if (keyDown || now.mouseMoved || (now.mouseLeft && !before.mouseLeft) || (now.mouseRight && !before.mouseRight)) {
        return Device::Keyboard;
    }
    return std::nullopt;
}

std::optional<Key> keyNamed(std::string_view name)
{
    for (size_t k = 0; k < kKeyCount; ++k) {
        if (kKeyNames[k] == name) {
            return static_cast<Key>(k);
        }
    }
    return std::nullopt;
}

} // namespace kr::game
