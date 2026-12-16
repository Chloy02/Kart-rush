// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The devices, once a frame: a DeviceState read from raylib, with the virtual keys of automation merged in, and the
// actions it holds, edge-detected. App owns it and updates it before the screen's update; main thread only (rule P3).
// Exclusive mode (automation) ignores the gamepad as well as the keyboard: GLFW reads joysticks from /dev/input, not
// through the display, so an off-screen run would otherwise see the owner's pad.
#pragma once

#include "game/app/InputMap.hpp"
#include "game/save/Settings.hpp"
#include "sim/SimTypes.hpp"

#include <array>
#include <cstddef>
#include <string>

namespace kr::game {

class Input {
  public:
    void update(); // reads the devices once per frame and merges the virtual keys
    [[nodiscard]] const DeviceState& state() const;
    [[nodiscard]] sim::InputCmd drive() const;  // mapDrive(state(), the bindings)
    [[nodiscard]] bool pressed(Action a) const; // held this frame and not in the previous one; Pause on its binding
    void setVirtualKey(Key k, bool down);       // automation: it goes through the same mapping as a real key
    void setExclusiveVirtual(bool on);          // automation: the real devices are ignored
    // M6 D20: the keys the drive and Pause read from the next update on (App::applySettings).
    void setBindings(const Bindings& b) { bindings_ = b; }
    // M6 D20: the key that went down this frame, as raylib's code (GetKeyPressed), 0 for none; rebinding captures
    // through it. 0 in exclusive mode.
    [[nodiscard]] KeyCode keyPressed() const { return keyPressed_; }
    // M6 D25: the text typed this frame (GetCharPressed), its ASCII characters only; empty in exclusive mode.
    [[nodiscard]] const std::string& typed() const { return typed_; }

  private:
    static constexpr size_t kActions = static_cast<size_t>(Action::Count);

    DeviceState state_;
    Bindings bindings_ = defaultBindings();
    std::array<bool, static_cast<size_t>(Key::Count)> virtualKeys_{};
    std::array<bool, kActions> held_{}, heldBefore_{};
    KeyCode keyPressed_ = 0;
    std::string typed_;
    bool exclusive_ = false;
};

} // namespace kr::game
