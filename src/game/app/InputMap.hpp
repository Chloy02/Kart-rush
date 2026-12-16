// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The keyboard and the gamepad, mapped to what the game asks of them: the levels the local kart drives on, and the
// actions. The mapping reads a DeviceState, one frame of the devices in our own types, so it is tested without a
// window; Input.cpp fills one from raylib (rule P6).
#pragma once

#include "sim/SimTypes.hpp"

#include <array>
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
// raylib's RIGHT_FACE_DOWN, RIGHT_TRIGGER_1 and MIDDLE_RIGHT
enum class PadButton : uint8_t { FaceDown, RightBumper, Start, Count };

// One frame of the devices, in our types, so the mapping is tested without a window.
struct DeviceState {
    std::array<bool, static_cast<size_t>(Key::Count)> keys{};
    bool padConnected = false;
    float padLeftX = 0.0f;                                 // raylib's axis: -1 left, +1 right
    float padLeftTrigger = -1.0f, padRightTrigger = -1.0f; // raylib's axes: -1 released, +1 fully pressed
    std::array<bool, static_cast<size_t>(PadButton::Count)> padButtons{};
};

enum class Action : uint8_t { Pause, Quit, Fullscreen, Screenshot, Count };

// The levels this frame asks for, already canonical (net::canonicalInput): steer and throttle in [-127, 127];
// positive steer turns left (the sim's convention, KartDrive.cpp); kFireHeld while fire is held, and never an edge or
// a charge: FireEdges makes those per tick (M3 D24).
// Throttle: W or Up minus S or Down, plus RT minus LT of a connected pad. Steer: A or Left minus D or Right, minus the
// pad's left stick x. Each sum is clamped to [-1, 1], then round(127 x). Fire: Space, or the pad's A or RB. The pad's
// fields count only while padConnected.
[[nodiscard]] sim::InputCmd mapDrive(const DeviceState& d);
// M6 D20: the same, with the keyboard's throttle, brake, steering and fire on `bindings`' keys; the pad as above.
// mapDrive(d) is this with defaultBindings(), unchanged. Task 18 defines it, and has DeviceState carry the bound keys'
// states.
[[nodiscard]] sim::InputCmd mapDrive(const DeviceState& d, const Bindings& bindings);
// Pause: Esc, P, or the pad's Start. Quit: Q. Fullscreen: F11, or either Alt with Enter. Screenshot: F12.
[[nodiscard]] bool actionHeld(const DeviceState& d, Action a);

// The key a script's press, release or tap names (Automation.hpp): its enumerator in lower case, as "w", "escape",
// "leftalt" or "f11". nullopt for any other text.
[[nodiscard]] std::optional<Key> keyNamed(std::string_view name);

} // namespace kr::game
