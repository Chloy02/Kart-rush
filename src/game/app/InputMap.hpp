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
    KpEnter,   // v1.1: menu select, as Enter
    Backspace, // v1.1: menu back, as Escape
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
    // v1.1: the mouse, in screen pixels (GetScreenWidth's, as the menus' layout); moved: since the previous frame.
    float mouseX = 0.0f, mouseY = 0.0f;
    bool mouseMoved = false, mouseLeft = false, mouseRight = false;
};

// v1.1: which device the player used last, for the menus' prompt glyphs.
enum class Device : uint8_t { Keyboard, Gamepad };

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
    FieldSelect, // v1.2: a text field's own Select and Back, without Space and Backspace, which type there
    FieldBack,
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
// The menus (v1.1): the arrows, W A S D, the d-pad or the left stick past half its travel move; Enter or keypad Enter
// (without Alt), Space or the pad's A select; Esc, Backspace, the right mouse button or the pad's B go back. In a text
// field (v1.2, review I2) FieldSelect and FieldBack are the same without Space and Backspace, which type and delete
// there (Input::typed), so a frame with both keeps them apart.
[[nodiscard]] bool actionHeld(const DeviceState& d, Action a);
// M6 D20: the same, but Pause is on `bindings`' Pause keys (from d.keyCodes) or the pad's Start.
[[nodiscard]] bool actionHeld(const DeviceState& d, Action a, const Bindings& bindings);

// v1.1: the press that changed the screen must not fire on the new one (Space and the pad's A select in the menus and
// fire in a match). While `swallowing`, a held fire is cleared from `cmd`; once fire is up, swallowing stops, so only a
// fresh press fires. Input sets swallowing at App's screen change.
[[nodiscard]] sim::InputCmd swallowFire(sim::InputCmd cmd, bool& swallowing);

// v1.1: the device a frame used, from the one before it: a key or mouse button going down, or the mouse moving, is the
// keyboard; a pad button going down or the stick moving past half its travel is the pad. nullopt: neither (a key held
// on, a resting stick's drift). Merely connecting a pad is not a use.
[[nodiscard]] std::optional<Device> deviceUsed(const DeviceState& before, const DeviceState& now);

// The key a script's press, release or tap names (Automation.hpp): its enumerator in lower case, as "w", "escape",
// "leftalt" or "f11". nullopt for any other text.
[[nodiscard]] std::optional<Key> keyNamed(std::string_view name);

} // namespace kr::game
