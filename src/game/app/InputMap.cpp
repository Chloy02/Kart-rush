// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/app/InputMap.hpp"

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

// +127 for `plus` alone, -127 for `minus` alone, 0 for both or neither.
int8_t level(bool plus, bool minus)
{
    return static_cast<int8_t>((plus ? 127 : 0) - (minus ? 127 : 0));
}

} // namespace

sim::InputCmd mapDrive(const DeviceState& d)
{
    // Placeholder until Task 2: the keyboard's full levels, with no gamepad.
    sim::InputCmd cmd;
    cmd.throttle = level(held(d, Key::W) || held(d, Key::Up), held(d, Key::S) || held(d, Key::Down));
    cmd.steer = level(held(d, Key::A) || held(d, Key::Left), held(d, Key::D) || held(d, Key::Right));
    return cmd;
}

bool actionHeld(const DeviceState& d, Action a)
{
    switch (a) {
    case Action::Pause:
        return held(d, Key::Escape) || held(d, Key::P);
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
