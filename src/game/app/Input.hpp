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
    // mapDrive(state(), the bindings) as of the last update, with a fire held since swallowHeldFire() cleared.
    [[nodiscard]] sim::InputCmd drive() const;
    [[nodiscard]] bool pressed(Action a) const; // held this frame and not in the previous one; Pause on its binding
    void setVirtualKey(Key k, bool down);       // automation: it goes through the same mapping as a real key
    void setExclusiveVirtual(bool on);          // automation: the real devices are ignored
    // M6 D20: the keys the drive and Pause read from the next update on (App::applySettings).
    void setBindings(const Bindings& b) { bindings_ = b; }
    // M6 D20: the key that went down this frame, as raylib's code (GetKeyPressed), 0 for none; rebinding captures
    // through it. 0 in exclusive mode.
    [[nodiscard]] KeyCode keyPressed() const { return keyPressed_; }
    // M6 D25: the text typed this frame (GetCharPressed), its ASCII characters only; empty in exclusive mode. v1.2: led
    // by a '\b' when Backspace went down or repeated (raylib's key queue has no repeats; held letters repeat here).
    [[nodiscard]] const std::string& typed() const { return typed_; }
    // v1.1: App calls it when the screen changes, so the press that started a match does not fire (swallowFire).
    void swallowHeldFire() { swallowFire_ = true; }
    // v1.1: the keyboard (and mouse) or the pad, whichever was used last (deviceUsed); the keyboard until one is.
    [[nodiscard]] Device lastDevice() const { return lastDevice_; }

  private:
    static constexpr size_t kActions = static_cast<size_t>(Action::Count);

    DeviceState state_;
    Bindings bindings_ = defaultBindings();
    std::array<bool, static_cast<size_t>(Key::Count)> virtualKeys_{};
    std::array<bool, kActions> held_{}, heldBefore_{};
    KeyCode keyPressed_ = 0;
    std::string typed_;
    sim::InputCmd drive_{};
    Device lastDevice_ = Device::Keyboard;
    bool exclusive_ = false, swallowFire_ = false, mouseRead_ = false;
};

} // namespace kr::game
