// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The geometry the kart simulation is built from, ported from spike S1: distances between segments, a sphere swept
// against a capsule, the kart's chassis axis, clipping a velocity against planes, and a sum that does not depend on
// the order of its terms. Everything is plain + - * / and sqrt on core::Vec3, so it gives the same bits on every
// platform (ADR-002).
//
// These are hot-path internals: they assert the simulation's MXCSR (core::simFpStateActive) rather than set it, so a
// test or a tool that calls one directly holds a core::ScopedSimFpState itself. None of them uses Jolt.
#pragma once

#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"
#include "core/Vec3.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <span>

namespace kr::sim {

struct Segment {
    core::Vec3 a, b;
};

// The distance between two segments, and the closest point on each (Ericson, Real-Time Collision Detection, 5.1.9).
// Total over degenerate input: a zero-length segment is a point, parallel and collinear segments pick the first closest
// pair the algorithm reaches, and nothing divides by zero. When sOut is given it receives p's parameter in [0, 1] at
// the closest pair (0 at p.a, 1 at p.b).
[[nodiscard]] float closestSegmentSegment(const Segment& p, const Segment& q, core::Vec3& onP, core::Vec3& onQ,
                                          float* sOut = nullptr);

[[nodiscard]] float distancePointSegment(core::Vec3 p, const Segment& s);

// Whether a sphere moved from start by delta touches the capsule (the segment grown by radiusSum, the sum of the
// sphere's radius and the capsule's), and if so the earliest fraction tHit of the move in [0, 1] at which it does. A
// sphere that starts inside gives tHit = 0 exactly. tHit is the first moment inside, within delta / 2^14 of the true
// contact, found by 14 bisection steps. It is left untouched on a miss.
[[nodiscard]] bool sweepSphereCapsule(core::Vec3 start, core::Vec3 delta, const Segment& capsule, float radiusSum,
                                      float& tHit);

// A kart's chassis axis: its centre plus and minus chassisHalfLen along its local Z axis.
[[nodiscard]] Segment kartSegment(const HandlingDef& h, const KartState& k);

// How deep two karts' chassis capsules overlap: 2 · chassisRadius minus the distance between their axes, or 0 when they
// are apart. Finite for karts at the same position (the full 2 · chassisRadius). Swapping the two karts gives the same
// depth up to rounding, not always the same bits, so a caller that needs bit-identical results orients the pair first:
// the contact normal and the order of the two karts belong to Task 12.
[[nodiscard]] float kartPairPenetration(const HandlingDef& h, const KartState& a, const KartState& b);

// A velocity moving into planes with these outward unit normals, made to slide: the velocity unchanged when no plane
// opposes it; else the first plane it can be flattened onto without entering another; else along the first crease of
// two planes that it can follow; else zero, for a velocity boxed in. Planes are tried in the order given, and a pair
// whose normals are parallel is no crease.
[[nodiscard]] core::Vec3 clipToPlanes(core::Vec3 v, std::span<const core::Vec3> normals);

// A sum of vectors that is the same whatever order they are added in (S1's FixAcc3): each component is kept as a
// 64-bit integer at a scale of 2^32, and integer addition is associative where float addition is not. It is how phase
// 4's Jacobi iteration sums the kart pairs' corrections, so that no result depends on which kart comes first.
//
// A term is truncated toward zero at 2^-32, so tiny terms vanish: a sum is exact only to about that per term. A
// component beyond ±2^20 saturates to it, and NaN counts as 0, because the conversion of a float to an integer that
// cannot hold it is undefined behaviour (the ASan build traps it). That leaves room for 2^11 - 1 saturated terms
// before an int64 wraps (2^11 terms of 2^52 would be exactly 2^63); the simulation adds a few dozen at most.
struct FixedAccumulator3 {
    int64_t x = 0, y = 0, z = 0;

    void add(core::Vec3 v)
    {
        assert(core::simFpStateActive());
        x += fixed(v.x);
        y += fixed(v.y);
        z += fixed(v.z);
    }

    [[nodiscard]] bool zero() const { return x == 0 && y == 0 && z == 0; }

    // The sum as floats. The integer-to-float conversion rounds in the MXCSR's mode, so this asserts the state.
    [[nodiscard]] core::Vec3 get() const
    {
        assert(core::simFpStateActive());
        return {static_cast<float>(x) * kInvScale, static_cast<float>(y) * kInvScale,
                static_cast<float>(z) * kInvScale};
    }

  private:
    static constexpr float kScale = 4294967296.0f;    // 2^32
    static constexpr float kInvScale = 1.0f / kScale; // exact: a power of two
    static constexpr float kLimit = 1048576.0f;       // 2^20

    [[nodiscard]] static int64_t fixed(float f)
    {
        if (std::isnan(f)) {
            return 0;
        }
        // Times 2^32 is exact, and at most 2^52 after the clamp, so the conversion truncates a value that fits.
        return static_cast<int64_t>(core::clamp(f, -kLimit, kLimit) * kScale);
    }
};

} // namespace kr::sim
