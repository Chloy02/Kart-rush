// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/app/InputMap.hpp"

#include <algorithm>
#include <cmath>

namespace kr::game {

namespace {

constexpr size_t kKeyCount = static_cast<size_t>(Key::Count);

// In Key's order.
constexpr std::array<std::string_view, kKeyCount> kKeyNames{"w",    "a",       "s",        "d",     "up",     "down",
                                                            "left", "right",   "space",    "enter", "escape", "p",
                                                            "q",    "leftalt", "rightalt", "f11",   "f12"};
static_assert(kKeyNames.back() == "f12", "one name per Key, in Key's order");

bool held(const DeviceState& d, Key k)
{
    return d.keys[static_cast<size_t>(k)];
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

float stick(float x)
{
    return std::copysign(std::max(0.0f, std::fabs(x) - 0.15f) / 0.85f, x);
}

// A level, clamped to [-1, 1], as the wire's byte: [-127, 127], so canonical.
int8_t wire(float v)
{
    return static_cast<int8_t>(std::lround(127.0f * std::clamp(v, -1.0f, 1.0f)));
}

} // namespace

sim::InputCmd mapDrive(const DeviceState& d)
{
    float throttle = level(held(d, Key::W) || held(d, Key::Up), held(d, Key::S) || held(d, Key::Down));
    float steer = level(held(d, Key::A) || held(d, Key::Left), held(d, Key::D) || held(d, Key::Right));
    if (d.padConnected) {
        throttle += trigger(d.padRightTrigger) - trigger(d.padLeftTrigger);
        steer -= stick(d.padLeftX); // the sim's steer is positive to the left; the stick's x is positive to the right
    }
    const bool fire =
        held(d, Key::Space) || (d.padConnected && (d.padButtons[static_cast<size_t>(PadButton::FaceDown)] ||
                                                   d.padButtons[static_cast<size_t>(PadButton::RightBumper)]));
    sim::InputCmd cmd;
    cmd.throttle = wire(throttle);
    cmd.steer = wire(steer);
    cmd.buttons = fire ? sim::kFireHeld : 0;
    return cmd;
}

bool actionHeld(const DeviceState& d, Action a)
{
    switch (a) {
    case Action::Pause:
        return held(d, Key::Escape) || held(d, Key::P) ||
               (d.padConnected && d.padButtons[static_cast<size_t>(PadButton::Start)]);
    case Action::Quit:
        return held(d, Key::Q);
    case Action::Fullscreen:
        return held(d, Key::F11) || ((held(d, Key::LeftAlt) || held(d, Key::RightAlt)) && held(d, Key::Enter));
    case Action::Screenshot:
        return held(d, Key::F12);
    case Action::Count:
        break;
    }
    return false;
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
