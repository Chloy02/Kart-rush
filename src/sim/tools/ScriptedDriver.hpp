// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The scripted driver: spike S1's random-walk input generator with its herding, in the shape of ADR-006's bot hook
// (think(world, seat, planTick) -> InputCmd). The scenarios, gates and benchmarks drive their karts with it, and the
// match harness gives it to server-side seats. It keeps its own LCG, never the sim's RNG, so driving a seat never
// disturbs the simulation's stream (ADR-006).
#pragma once

#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"

#include <cstdint>

namespace kr::sim {

// Where S1's mixed scenario runs. Open: the open floor, which is heavy on kart-against-kart contacts. Deck: the railed
// bridge deck, which is heavy on arena contacts (S1's "dense deck").
enum class Site : uint8_t { Open, Deck };

struct ScriptedDriverOptions {
    Site site = Site::Open;
    uint32_t seed = 1000;
    uint16_t firePressEveryTicks = 0; // 0: never fire
};

// One seat's driver. S1's InputGen: each tick the throttle changes with probability 1/20 (70% full, 20% none, 10%
// full reverse) and the steer with probability 1/8 (any value), and both otherwise stay as they were. Then S1's
// herding: a kart farther than 14 m (Open) or 20 m (Deck) from the site's centre steers fully towards it, and does not
// reverse while it faces away from it, so that the karts keep meeting.
//
// Call it once per tick, in tick order: the walk's state advances on every call and the next call starts from the
// input this one returned, as S1's does. It is deterministic in (seed, its calls, the world it is shown), whatever the
// calling thread's MXCSR: it runs in the sim's floating-point state, because its comparisons decide inputs that
// become sim state.
class ScriptedDriver {
  public:
    explicit ScriptedDriver(ScriptedDriverOptions o);

    // The seat's input for planTick, from the state w. An empty seat (or one past the last) gets the walk without the
    // herding. With firePressEveryTicks = N, seat s taps fire on the ticks where (planTick + s) % N == 0: Held and
    // Pressed on that tick, then Released (after one tick held) on the next call, so the history is a legal one: a
    // release always follows a press. Seats are staggered by their number, as separate players' presses would be.
    // N must be at least 2: N = 1 would give Held | Pressed on every tick with no release between, which no input
    // history has.
    [[nodiscard]] InputCmd think(const WorldState& w, uint8_t seat, Tick planTick);

  private:
    ScriptedDriverOptions options_;
    uint32_t lcg_;
    InputCmd last_{};      // the previous call's steer and throttle, after herding (S1's `m.last`)
    bool tapHeld_ = false; // the previous call pressed fire, so this one releases it
};

// The driver S1's initMixedGen gives seat `seat`: seed 1000 + 77 × seat.
[[nodiscard]] ScriptedDriver mixedDriverFor(uint8_t seat, Site site, uint16_t firePressEveryTicks = 0);

} // namespace kr::sim
