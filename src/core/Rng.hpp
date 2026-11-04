// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// PCG32 (XSH RR) by Melissa E. O'Neill, https://www.pcg-random.org — original implementation of the published
// algorithm. Its output is checked against the pcg-c-basic reference.
//
// The simulation's random numbers. Why not <random>: the standard leaves its distributions implementation-defined, so
// one seed would give different streams on libstdc++ and on another library. Everything here is fixed-width integer
// arithmetic, so a seed gives the same stream on every platform and compiler, which the lockstep simulation and its
// replays depend on (ADR-002).
#pragma once

#include <cstdint>
#include <type_traits>

namespace kr::core {

class Rng {
  public:
    // Seeds like pcg32_srandom_r. initSeq picks one of 2^63 independent streams (its top bit is dropped) and
    // initState is where in the stream to start; any values are fine, including 0.
    Rng(uint64_t initState, uint64_t initSeq);

    // Uniform over all 2^32 values.
    uint32_t nextU32();

    // Uniform in [0, bound) with no modulo bias, by Lemire's multiply-and-reject method. Requires bound >= 1
    // (asserted in debug builds). Redraws are rare and never happen for a power of two, and how many a call consumes
    // depends only on the state, so every peer stays in step.
    uint32_t nextBelow(uint32_t bound);

    // Uniform in [lo, hi], both ends included. Requires lo <= hi (asserted in debug builds); any such pair works, up
    // to the whole int32_t range.
    int32_t nextRange(int32_t lo, int32_t hi);

    // Uniform in [0, 1): the top 24 bits of a draw times 2^-24. A float holds 24 bits exactly, so every result is
    // exact and 1.0f is never reached.
    float nextFloat01();

    // The generator's two words, the same ones as the reference's pcg32_random_t, for snapshots and state hashes.
    [[nodiscard]] uint64_t state() const { return state_; }
    [[nodiscard]] uint64_t increment() const { return inc_; }

    // Restores a generator from the words state() and increment() returned. PCG requires an odd increment: an even one
    // shortens the generator's period. A real snapshot already has an odd one, so only a corrupt or hostile snapshot is
    // changed here, by setting the low bit.
    [[nodiscard]] static Rng fromRaw(uint64_t state, uint64_t increment);

  private:
    Rng() = default; // for fromRaw only: a generator nobody seeded would have an even increment

    uint64_t state_ = 0;
    uint64_t inc_ = 0;
};

// ADR-002 rule 1: the RNG lives inside sim structs that rollback copies and the state hash covers, so it must stay
// plain data with no padding.
static_assert(std::is_trivially_copyable_v<Rng>);
static_assert(std::has_unique_object_representations_v<Rng>);

} // namespace kr::core
