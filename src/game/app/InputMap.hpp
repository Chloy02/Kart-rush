// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The keyboard and the gamepad, mapped to what the game asks of them: the levels the local kart drives on, and the
// actions. The mapping reads a DeviceState, one frame of the devices in our own types, so it is tested without a
// window; Input.cpp fills one from raylib (rule P6).
#pragma once

#include "sim/SimTypes.hpp"

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace kr::game {

struct Bindings; // game/save/Settings.hpp

enum class Key : uint8_t {
    W,
    A,
    S,
    D,
    Up,
    Down,
    Left,
    Right,
    Space,
    Enter,
    Escape,
    P,
    Q,
    LeftAlt,
    RightAlt,
    F11,
    F12,
    Count
};
// raylib's RIGHT_FACE_DOWN (A), RIGHT_TRIGGER_1, MIDDLE_RIGHT, RIGHT_FACE_RIGHT (B) and LEFT_FACE_UP, _DOWN, _LEFT and
// _RIGHT (the d-pad)
enum class PadButton : uint8_t {
    FaceDown,
    RightBumper,
    Start,
    FaceRight,
    DpadUp,
    DpadDown,
    DpadLeft,
    DpadRight,
    Count
};

// raylib's key codes run below this (KEY_KB_MENU is 348).
inline constexpr size_t kKeyCodes = 512;

// One frame of the devices, in our types, so the mapping is tested without a window.
struct DeviceState {
    std::array<bool, static_cast<size_t>(Key::Count)> keys{};
    // M6 D20: raylib's key codes held: every Key's, and every key the bindings name. mapDrive(d, bindings) reads these.
    std::bitset<kKeyCodes> keyCodes;
    bool padConnected = false;
    float padLeftX = 0.0f, padLeftY = 0.0f;                // raylib's axes: -1 left or up, +1 right or down
    float padLeftTrigger = -1.0f, padRightTrigger = -1.0f; // raylib's axes: -1 released, +1 fully pressed
    std::array<bool, static_cast<size_t>(PadButton::Count)> padButtons{};
};

// The Menu* actions drive the menus (M6 D24).
enum class Action : uint8_t {
    Pause,
    Quit,
    Fullscreen,
    Screenshot,
    MenuUp,
    MenuDown,
    MenuLeft,
    MenuRight,
    MenuSelect,
    MenuBack,
    Count
};

// The levels this frame asks for, already canonical (net::canonicalInput): steer and throttle in [-127, 127];
// positive steer turns left (the sim's convention, KartDrive.cpp); kFireHeld while fire is held, and never an edge or
// a charge: FireEdges makes those per tick (M3 D24).
// Throttle: W or Up minus S or Down, plus RT minus LT of a connected pad. Steer: A or Left minus D or Right, minus the
// pad's left stick x. Each sum is clamped to [-1, 1], then round(127 x). Fire: Space, or the pad's A or RB. The pad's
// fields count only while padConnected.
[[nodiscard]] sim::InputCmd mapDrive(const DeviceState& d);
// M6 D20: the same, with the keyboard's throttle, brake, steering and fire on `bindings`' keys, read from d.keyCodes;
// the pad as above. With defaultBindings() and keyCodes filled as Input fills them, it equals mapDrive(d).
[[nodiscard]] sim::InputCmd mapDrive(const DeviceState& d, const Bindings& bindings);
// Pause: Esc, P, or the pad's Start. Quit: Q. Fullscreen: F11, or either Alt with Enter. Screenshot: F12.
// The menus: the arrows, the d-pad or the left stick past half its travel; Enter (without Alt) or the pad's A selects,
// Esc or the pad's B goes back.
[[nodiscard]] bool actionHeld(const DeviceState& d, Action a);
// M6 D20: the same, but Pause is on `bindings`' Pause keys (from d.keyCodes) or the pad's Start.
[[nodiscard]] bool actionHeld(const DeviceState& d, Action a, const Bindings& bindings);

// The key a script's press, release or tap names (Automation.hpp): its enumerator in lower case, as "w", "escape",
// "leftalt" or "f11". nullopt for any other text.
[[nodiscard]] std::optional<Key> keyNamed(std::string_view name);

} // namespace kr::game
