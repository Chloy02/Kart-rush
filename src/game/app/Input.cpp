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
    GAMEPAD_BUTTON_RIGHT_FACE_DOWN,  GAMEPAD_BUTTON_RIGHT_TRIGGER_1, GAMEPAD_BUTTON_MIDDLE_RIGHT,
    GAMEPAD_BUTTON_RIGHT_FACE_RIGHT, GAMEPAD_BUTTON_LEFT_FACE_UP,    GAMEPAD_BUTTON_LEFT_FACE_DOWN,
    GAMEPAD_BUTTON_LEFT_FACE_LEFT,   GAMEPAD_BUTTON_LEFT_FACE_RIGHT};
static_assert(kRaylibPadButtons.back() == GAMEPAD_BUTTON_LEFT_FACE_RIGHT, "one raylib button per PadButton");
constexpr int kPad = 0; // the first gamepad

} // namespace

void Input::update()
{
    DeviceState next;
    for (size_t k = 0; k < next.keys.size(); ++k) {
        next.keys[k] = virtualKeys_[k] || (!exclusive_ && IsKeyDown(kRaylibKeys[k]));
        next.keyCodes[static_cast<size_t>(kRaylibKeys[k])] = next.keys[k];
    }
    for (const auto& action : bindings_.keys) {
        for (const KeyCode code : action) {
            if (code > 0 && static_cast<size_t>(code) < kKeyCodes && !exclusive_ && IsKeyDown(code)) {
                next.keyCodes.set(static_cast<size_t>(code));
            }
        }
    }
    // raylib's queues hold this frame's presses and characters; it empties them at the next poll.
    keyPressed_ = 0;
    typed_.clear();
    for (int key = GetKeyPressed(); key != 0; key = GetKeyPressed()) {
        if (keyPressed_ == 0 && !exclusive_) {
            keyPressed_ = static_cast<KeyCode>(key);
        }
    }
    for (int c = GetCharPressed(); c != 0; c = GetCharPressed()) {
        if (c < 0x80 && !exclusive_) {
            typed_.push_back(static_cast<char>(c));
        }
    }
    if (!exclusive_ && IsGamepadAvailable(kPad)) {
        next.padConnected = true;
        next.padLeftX = GetGamepadAxisMovement(kPad, GAMEPAD_AXIS_LEFT_X);
        next.padLeftY = GetGamepadAxisMovement(kPad, GAMEPAD_AXIS_LEFT_Y);
        next.padLeftTrigger = GetGamepadAxisMovement(kPad, GAMEPAD_AXIS_LEFT_TRIGGER);
        next.padRightTrigger = GetGamepadAxisMovement(kPad, GAMEPAD_AXIS_RIGHT_TRIGGER);
        for (size_t b = 0; b < next.padButtons.size(); ++b) {
            next.padButtons[b] = IsGamepadButtonDown(kPad, kRaylibPadButtons[b]);
        }
    }
    state_ = next;
    heldBefore_ = held_;
    for (size_t a = 0; a < kActions; ++a) {
        held_[a] = actionHeld(state_, static_cast<Action>(a), bindings_);
    }
}

const DeviceState& Input::state() const
{
    return state_;
}

sim::InputCmd Input::drive() const
{
    return mapDrive(state_, bindings_);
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
