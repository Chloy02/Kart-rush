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

} // namespace

void Input::update()
{
    DeviceState next; // the gamepad stays disconnected until Task 2 reads it
    for (size_t k = 0; k < next.keys.size(); ++k) {
        next.keys[k] = virtualKeys_[k] || (!exclusive_ && IsKeyDown(kRaylibKeys[k]));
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
