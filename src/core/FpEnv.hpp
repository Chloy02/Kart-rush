// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The floating-point state the simulation runs in (ADR-002 rule 4). SSE arithmetic obeys the MXCSR register of the
// thread that runs it. Three of its settings change results: the rounding mode, flush-to-zero (FTZ: a denormal result
// becomes 0) and denormals-are-zero (DAZ: a denormal operand reads as 0). A fourth, the exception masks, decides what
// 0/0 or an overflow does: with the exception masked the result is NaN or infinity, and with it unmasked the process
// gets a signal. The simulation pins all of them, so that every peer rounds, flushes and recovers the same way.
//
// Other code on the same thread can change them: the client's simulation thread also makes GL calls, and drivers
// are known to. So the simulation sets the state at the start of every step and asserts it; tests and tools that run
// simulation code on their own threads use ScopedSimFpState.
//
// MXCSR belongs to one thread: setting it here changes nothing for any other. A new thread does not reliably start in
// this state: Linux threads inherit their creator's MXCSR, Windows threads start at 0x1F80. Every thread that runs
// simulation code opens its own ScopedSimFpState.
#pragma once

#include <cstdint>

namespace kr::core {

// The simulation's MXCSR: bit 15 FTZ, bit 6 DAZ, bits 7-12 all six exceptions masked, bits 13-14 round to nearest. Bits
// 0-5 are sticky exception flags: results rather than settings, so setting this value clears them and
// simFpStateActive ignores them.
inline constexpr uint32_t kSimMxcsr = 0x9FC0;

// Puts the calling thread into the simulation's floating-point state.
void setSimFpState();

// Whether the calling thread is in it now: every MXCSR bit except the sticky flags equals kSimMxcsr's.
[[nodiscard]] bool simFpStateActive();

// Puts the calling thread into the simulation's state for the lifetime of the object, then back into the MXCSR it
// found, so that code outside the simulation (a render call, a test) is not left flushing denormals. Scopes nest.
//
// It restores a value, so it must be destroyed on the thread that created it, in reverse order of creation. That
// is also why it can be neither copied nor moved: declaring the copy operations deleted leaves it without move
// operations too.
class ScopedSimFpState {
  public:
    // [[nodiscard]]: a discarded temporary, ScopedSimFpState{}; or ScopedSimFpState();, sets the state and puts it back
    // at the end of that same statement. The guard needs a name that lasts: ScopedSimFpState scope;
    [[nodiscard]] ScopedSimFpState();
    ~ScopedSimFpState();

    ScopedSimFpState(const ScopedSimFpState&) = delete;
    ScopedSimFpState& operator=(const ScopedSimFpState&) = delete;

  private:
    uint32_t saved_;
};

} // namespace kr::core
