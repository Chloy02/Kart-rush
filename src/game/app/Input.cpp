// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/app/Input.hpp"

#include <raylib.h>

namespace kr::game {

namespace {

// raylib's key for each Key, in Key's order.
constexpr std::array<int, static_cast<size_t>(Key::Count)> kRaylibKeys{
    KEY_W,     KEY_A,      KEY_S, KEY_D, KEY_UP,       KEY_DOWN,      KEY_LEFT, KEY_RIGHT, KEY_SPACE,
    KEY_ENTER, KEY_ESCAPE, KEY_P, KEY_Q, KEY_LEFT_ALT, KEY_RIGHT_ALT, KEY_F11,  KEY_F12};
static_assert(kRaylibKeys.back() == KEY_F12, "one raylib key per Key, in Key's order");

// raylib's button for each PadButton, in PadButton's order.
constexpr std::array<int, static_cast<size_t>(PadButton::Count)> kRaylibPadButtons{
    GAMEPAD_BUTTON_RIGHT_FACE_DOWN, GAMEPAD_BUTTON_RIGHT_TRIGGER_1, GAMEPAD_BUTTON_MIDDLE_RIGHT};
constexpr int kPad = 0; // the first gamepad

} // namespace

void Input::update()
{
    DeviceState next;
    for (size_t k = 0; k < next.keys.size(); ++k) {
        next.keys[k] = virtualKeys_[k] || (!exclusive_ && IsKeyDown(kRaylibKeys[k]));
    }
    if (!exclusive_ && IsGamepadAvailable(kPad)) {
        next.padConnected = true;
        next.padLeftX = GetGamepadAxisMovement(kPad, GAMEPAD_AXIS_LEFT_X);
        next.padLeftTrigger = GetGamepadAxisMovement(kPad, GAMEPAD_AXIS_LEFT_TRIGGER);
        next.padRightTrigger = GetGamepadAxisMovement(kPad, GAMEPAD_AXIS_RIGHT_TRIGGER);
        for (size_t b = 0; b < next.padButtons.size(); ++b) {
            next.padButtons[b] = IsGamepadButtonDown(kPad, kRaylibPadButtons[b]);
        }
    }
    state_ = next;
    heldBefore_ = held_;
    for (size_t a = 0; a < kActions; ++a) {
        held_[a] = actionHeld(state_, static_cast<Action>(a));
    }
}

const DeviceState& Input::state() const
{
    return state_;
}

sim::InputCmd Input::drive() const
{
    return mapDrive(state_);
}

bool Input::pressed(Action a) const
{
    const auto i = static_cast<size_t>(a);
    return i < kActions && held_[i] && !heldBefore_[i];
}

void Input::setVirtualKey(Key k, bool down)
{
    if (const auto i = static_cast<size_t>(k); i < virtualKeys_.size()) {
        virtualKeys_[i] = down;
    }
}

void Input::setExclusiveVirtual(bool on)
{
    exclusive_ = on;
}

} // namespace kr::game
