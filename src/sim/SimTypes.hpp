// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The simulation's basic numbers and its unit of input. Every later M1 task codes against these (Task 1a's contract);
// they change only through the coordinator.
#pragma once

#include <cstdint>
#include <type_traits>

namespace kr::sim {

// WorldState::tick == T is the state at the start of tick T: stepping it once gives the state of tick T + 1.
using Tick = uint32_t;

inline constexpr int kTickHz = 60;
inline constexpr float kDt = 1.0f / 60.0f;
inline constexpr int kMaxKarts = 8;
inline constexpr int kMaxEntities = 64;
inline constexpr int kNumWheels = 4;
// A seat field that names no seat, such as an event's second seat when only one kart took part.
inline constexpr uint8_t kNoSeat = 0xFF;

// One kart's input for one tick: 4 bytes, the unit the wire carries (ADR-004).
struct InputCmd {
    int8_t steer = 0;    // [-127, 127], S1's sign convention
    int8_t throttle = 0; // [-127, 127]; below 0 brakes, then reverses
    uint8_t buttons = 0; // kFireHeld | kFirePressed | kFireReleased
    uint8_t charge = 0;  // ticks held, saturating at 255, with kFireReleased; on the wire, but the sim ignores it (M7)
    friend bool operator==(const InputCmd&, const InputCmd&) = default;
};
static_assert(sizeof(InputCmd) == 4 && std::is_trivially_copyable_v<InputCmd>);

// The fire button as a level, held, and its two edges, pressed and released on the tick they happen.
inline constexpr uint8_t kFireHeld = 1u << 0, kFirePressed = 1u << 1, kFireReleased = 1u << 2;

// The repeat rule: when a tick's input is missing, the previous one stands in for it, but only its levels. An edge or
// a charge belongs to the tick it happened on, so repeating one would fire twice. Keeps steer, throttle and kFireHeld;
// every other button bit and the charge become 0.
[[nodiscard]] constexpr InputCmd levelsOnly(InputCmd c)
{
    c.buttons = static_cast<uint8_t>(c.buttons & kFireHeld);
    c.charge = 0;
    return c;
}

} // namespace kr::sim
