// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Phase 4 of the tick (ADR-003): kart against kart. Ported from S1's phaseKartVsKart, pairContact and sweptPairContact.
//
// Every pair is judged from the same post-sweep positions, and nothing one pair does is seen by another until the next
// Jacobi pass. Together with the fixed-point sums (FixedAccumulator3), that makes the result independent of the order
// the pairs are visited in. It must also not depend on which seat a kart sits in, and two things in the arithmetic
// would let it: closestSegmentSegment and kartPairPenetration give the same answer for (a, b) and (b, a) only up to
// rounding, and the contact normal points from one kart to the other. So each pair is oriented first, by position, and
// everything about the pair (the contact, the normal, the response) comes from that one call.
#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"
#include "core/Vec3.hpp"
#include "sim/Phases.hpp"
#include "sim/world/Geometry.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>

namespace kr::sim {

using core::dot;
using core::Vec3;

namespace {

// Closest points nearer than this have no usable direction between them: the pair's normal comes from the karts'
// centres instead.
constexpr float kMinNormalDistance = 1.0e-5f;
// The velocity response acts along the ground, so that a bump pushes along it and does not launch. Only a normal whose
// horizontal part is shorter than this, one kart on top of the other, is used as it is, and so kicks vertically (S1's
// behaviour): there is no ground direction to push along.
constexpr float kMinHorizontalNormal = 0.3f;
// A pair that moved this fraction of a chassis radius relative to each other in one tick is sub-stepped (about 22 m/s
// of closing speed at 60 Hz), since the end-of-tick closest points degenerate once the capsule axes overlap.
constexpr float kFastPairRadiusFraction = 0.8f;
// Sub-steps are half a chassis radius of relative motion apart. The cap is far above anything the speed clamps allow
// (about 7 steps for two karts at 40 m/s head-on) and only bounds the cost of a state that is not a real one.
constexpr int kMaxSweepSteps = 64;
// Capsules this close after the resolution touch, for M3's rams (D8): a pair separated to the slop, or left just apart
// by a rounding, still counts.
constexpr float kTouchingGap = 1.0e-3f;

struct PairContact {
    bool hit = false;
    Vec3 n;           // from the pair's first kart to its second, unit length
    float pen = 0.0f; // the overlap along n (m)
};

// Whether a kart takes part in contacts: an occupied seat whose kart is driving.
[[nodiscard]] bool isLive(const KartState& k)
{
    return k.active != 0 && k.life == LifeState::Driving;
}

struct OrderedPair {
    size_t first, second; // seats
};

// The canonical order of the pair of seats i < j, from the karts' intrinsic state: the one with the smaller x comes
// first, then the smaller z, then the smaller y. The seat is the last tie-break and only ever decides between karts at
// equal positions in all three, such as two placed at one spawn: then the lower seat is first. Never use the seat
// before the position: it would make the result depend on who sits where.
[[nodiscard]] OrderedPair orientPair(const WorldState& w, size_t i, size_t j)
{
    const Vec3 pi = w.karts[i].position;
    const Vec3 pj = w.karts[j].position;
    bool jFirst = false;
    if (pj.x != pi.x) {
        jFirst = pj.x < pi.x;
    } else if (pj.z != pi.z) {
        jFirst = pj.z < pi.z;
    } else if (pj.y != pi.y) {
        jFirst = pj.y < pi.y;
    }
    return jFirst ? OrderedPair{j, i} : OrderedPair{i, j};
}

// The direction from a to b for karts whose axes touch or cross, so that the closest points coincide: along the
// ground from a's centre to b's, or +X when the centres coincide too.
[[nodiscard]] Vec3 fallbackNormal(const KartState& a, const KartState& b)
{
    Vec3 d = b.position - a.position;
    d.y = 0.0f;
    const Vec3 n = core::normalized(d);
    return n == Vec3{} ? Vec3{1.0f, 0.0f, 0.0f} : n;
}

// The discrete contact of two karts' chassis capsules: the overlap and the normal from a to b. A pair with no finite
// distance (a NaN pose) has no contact, rather than a NaN normal.
[[nodiscard]] PairContact pairContact(const HandlingDef& h, const KartState& a, const KartState& b)
{
    Vec3 onA;
    Vec3 onB;
    const float dist = closestSegmentSegment(kartSegment(h, a), kartSegment(h, b), onA, onB);
    const float contactDist = 2.0f * h.chassisRadius;
    PairContact pc;
    if (!(dist < contactDist)) {
        return pc;
    }
    pc.hit = true;
    pc.n = dist > kMinNormalDistance ? (onB - onA) / dist : fallbackNormal(a, b);
    pc.pen = contactDist - dist;
    return pc;
}

// Whether two karts' chassis capsules are within kTouchingGap of each other (a NaN pose never touches).
[[nodiscard]] bool capsulesTouch(const HandlingDef& h, const KartState& a, const KartState& b)
{
    Vec3 onA;
    Vec3 onB;
    const float dist = closestSegmentSegment(kartSegment(h, a), kartSegment(h, b), onA, onB);
    return dist <= 2.0f * h.chassisRadius + kTouchingGap;
}

// pairContact for a pair that may have passed through each other in the tick. Closest points at the tick's end are
// unreliable once the capsule axes overlap along their length, which relative motion beyond about 0.9 m per tick
// causes, and they give an arbitrary perpendicular normal. For a pair that was apart at the start, the relative motion
// is sub-stepped up to the first overlap, the normal is taken from the last separated sub-step, which is well defined,
// and the depth along it from the end-of-tick capsules, projected on it (a separating-axis test). That also covers a
// complete pass-through within one tick. usedSweep says the result came from it, for the diagnostics.
[[nodiscard]] PairContact sweptPairContact(const HandlingDef& h, const KartState& a, const KartState& b, Vec3 startA,
                                           Vec3 startB, bool& usedSweep)
{
    usedSweep = false;
    const Vec3 moveA = a.position - startA;
    const Vec3 moveB = b.position - startB;
    const float relative = core::length(moveB - moveA);
    const PairContact atEnd = pairContact(h, a, b);
    // Written so that a NaN takes this way out too: the discrete contact is reliable for a slow pair.
    if (!(relative >= kFastPairRadiusFraction * h.chassisRadius)) {
        return atEnd;
    }
    KartState sa = a;
    KartState sb = b;
    sa.position = startA;
    sb.position = startB;
    if (pairContact(h, sa, sb).hit) {
        return atEnd; // a persistent contact: it was touching already, and the end-of-tick answer stands
    }
    const float contactDist = 2.0f * h.chassisRadius;
    // Capped as a float, before the conversion: an infinite relative motion cannot be converted to an int.
    const float stepsBelowCap = std::min(relative / (0.5f * h.chassisRadius), static_cast<float>(kMaxSweepSteps - 1));
    const int steps = static_cast<int>(stepsBelowCap) + 1;
    Vec3 lastSeparatedNormal;
    for (int i = 0; i <= steps; ++i) {
        const float f = static_cast<float>(i) / static_cast<float>(steps);
        sa.position = startA + moveA * f;
        sb.position = startB + moveB * f;
        Vec3 onA;
        Vec3 onB;
        const float dist = closestSegmentSegment(kartSegment(h, sa), kartSegment(h, sb), onA, onB);
        if (dist >= contactDist) {
            lastSeparatedNormal = (onB - onA) / dist; // dist is at least the contact distance, so never 0
            continue;
        }
        if (i == 0) {
            return atEnd;
        }
        // The first overlap is at sub-step i: the depth of the end-of-tick capsules along the last separated normal.
        const Segment segA = kartSegment(h, a);
        const Segment segB = kartSegment(h, b);
        const Vec3 n = lastSeparatedNormal;
        const float maxA = std::max(dot(segA.a, n), dot(segA.b, n)) + h.chassisRadius;
        const float minB = std::min(dot(segB.a, n), dot(segB.b, n)) - h.chassisRadius;
        const float depth = maxA - minB;
        PairContact swept;
        if (depth <= 0.0f) {
            return swept; // they touched on the way but are apart along n by the end
        }
        swept.hit = true;
        swept.n = n;
        swept.pen = depth;
        usedSweep = true;
        return swept;
    }
    return atEnd;
}

using PairTable = std::array<std::array<bool, kMaxKarts>, kMaxKarts>;

} // namespace

void resolveKartContacts(const HandlingDef& h, WorldState& w, std::span<const KartScratch, kMaxKarts> scratch,
                         const ChassisSweeper& sweeper, EventBuffer& events, StepDiagnostics& diag,
                         uint32_t* touchingPairs)
{
    assert(core::simFpStateActive());
    constexpr size_t kSeats = kMaxKarts;

    // (a) The contacts from the post-sweep positions, and the velocity response to them: an exchange of momentum with
    // a speed-dependent restitution, then the scripted bump. The velocity changes are applied only once every pair has
    // been judged, so that no pair sees another's.
    std::array<std::array<PairContact, kSeats>, kSeats> first{}; // by oriented pair: [a][b]
    std::array<FixedAccumulator3, kSeats> dv{};
    PairTable bumpedPair{};
    std::array<bool, kSeats> bumped{};
    for (size_t i = 0; i < kSeats; ++i) {
        for (size_t j = i + 1; j < kSeats; ++j) {
            if (!isLive(w.karts[i]) || !isLive(w.karts[j])) {
                continue;
            }
            const auto [a, b] = orientPair(w, i, j);
            const KartState& ka = w.karts[a];
            const KartState& kb = w.karts[b];
            bool swept = false;
            const PairContact pc =
                sweptPairContact(h, ka, kb, scratch[a].startPosition, scratch[b].startPosition, swept);
            if (swept) {
                ++diag.tunnelFixes;
            }
            first[a][b] = pc;
            if (!pc.hit) {
                continue;
            }
            ++diag.kartContacts;
            // A push along the ground; a normal that is mostly vertical has no ground direction and is used as it is,
            // so a stacked pair gets the full vertical kick (S1's behaviour).
            Vec3 nimp{pc.n.x, 0.0f, pc.n.z};
            const float horizontal = core::length(nimp);
            nimp = horizontal > kMinHorizontalNormal ? nimp / horizontal : pc.n;
            const float vn = dot(kb.velocity - ka.velocity, nimp);
            if (vn >= 0.0f) {
                continue; // moving apart already
            }
            const float closing = -vn;
            const float e =
                core::lerp(h.restitutionLow, h.restitutionHigh,
                           core::clamp((closing - h.restitutionV0) / (h.restitutionV1 - h.restitutionV0), 0.0f, 1.0f));
            const float jn = 0.5f * (1.0f + e) * closing; // equal masses
            dv[a].add(nimp * -jn);
            dv[b].add(nimp * jn);
            if (w.pairCooldown[a][b] == 0 && closing > h.bumpMinClosing) {
                const float kick = std::min(h.bumpKickMax, h.bumpKickBase + h.bumpKickGain * closing);
                dv[a].add(nimp * (-0.5f * kick));
                dv[b].add(nimp * (0.5f * kick));
                bumpedPair[a][b] = bumpedPair[b][a] = true;
                bumped[a] = bumped[b] = true;
                ++diag.bumps;
            }
        }
    }
    const uint8_t cooldown = static_cast<uint8_t>(std::clamp(h.bumpCooldownTicks, 0, 255));
    for (size_t i = 0; i < kSeats; ++i) {
        if (!dv[i].zero()) {
            w.karts[i].velocity += dv[i].get();
        }
        if (bumped[i]) {
            w.karts[i].flags = static_cast<uint8_t>(w.karts[i].flags | kBumped);
        }
        for (size_t j = 0; j < kSeats; ++j) {
            if (bumpedPair[i][j]) {
                w.pairCooldown[i][j] = cooldown;
            }
        }
    }

    // (b) Positional Jacobi iterations. Each kart's total correction of a pass is swept through the arena, so a
    // separation never pushes a kart into a wall; a kart that the wall held back is blocked for the next pass, and its
    // partner takes the whole correction.
    std::array<bool, kSeats> blocked{};
    for (int iter = 0; iter < h.jacobiIterations; ++iter) {
        std::array<FixedAccumulator3, kSeats> dp{};
        bool any = false;
        for (size_t i = 0; i < kSeats; ++i) {
            for (size_t j = i + 1; j < kSeats; ++j) {
                if (!isLive(w.karts[i]) || !isLive(w.karts[j])) {
                    continue;
                }
                const auto [a, b] = orientPair(w, i, j);
                // The first pass sees the positions of (a), so its swept contacts stand.
                const PairContact pc = iter == 0 ? first[a][b] : pairContact(h, w.karts[a], w.karts[b]);
                if (!pc.hit || pc.pen <= h.separationSlop) {
                    continue;
                }
                float wa = 0.5f;
                float wb = 0.5f;
                if (blocked[a] && !blocked[b]) {
                    wa = 0.0f;
                    wb = 1.0f;
                } else if (blocked[b] && !blocked[a]) {
                    wa = 1.0f;
                    wb = 0.0f;
                }
                const float correction = pc.pen - h.separationSlop;
                dp[a].add(pc.n * (-correction * wa));
                dp[b].add(pc.n * (correction * wb));
                any = true;
            }
        }
        if (!any) {
            break;
        }
        for (size_t i = 0; i < kSeats; ++i) {
            if (dp[i].zero()) {
                continue;
            }
            KartState& k = w.karts[i];
            const Vec3 displacement = dp[i].get();
            const SweepResult result = sweeper.sweep(k.position, k.orientation, displacement);
            diag.hitOverflow += static_cast<uint32_t>(std::max(0, result.hitOverflow));
            blocked[i] = core::length(result.position - k.position) < 0.5f * core::length(displacement);
            k.position = result.position;
            respondToArenaContacts(h, k, result, false);
        }
    }

    // The bumps are events, pushed once the loops are done, with the lower seat first whichever way the pair was
    // oriented: the wire carries seats, and the two ends must agree on the pair.
    for (size_t i = 0; i < kSeats; ++i) {
        for (size_t j = i + 1; j < kSeats; ++j) {
            if (bumpedPair[i][j]) {
                events.push(SimEvent{.tick = w.tick,
                                     .kind = EventKind::KartBump,
                                     .seatA = static_cast<uint8_t>(i),
                                     .seatB = static_cast<uint8_t>(j)});
            }
        }
    }

    // M3 (D8): the touching pairs, judged from the same final positions, one bit per pair in M1's pair order. Only when
    // asked for, so that the combat-off step does exactly M1's work.
    float maxPenetration = 0.0f;
    uint32_t touching = 0;
    uint32_t bit = 1;
    for (size_t i = 0; i < kSeats; ++i) {
        for (size_t j = i + 1; j < kSeats; ++j, bit <<= 1) {
            if (isLive(w.karts[i]) && isLive(w.karts[j])) {
                // Oriented like every other call, so the figure is the same whichever seats the karts are in.
                const auto [a, b] = orientPair(w, i, j);
                maxPenetration = std::max(maxPenetration, kartPairPenetration(h, w.karts[a], w.karts[b]));
                if (touchingPairs != nullptr && capsulesTouch(h, w.karts[a], w.karts[b])) {
                    touching |= bit;
                }
            }
        }
    }
    diag.maxPairPenetrationAfter = maxPenetration;
    if (touchingPairs != nullptr) {
        *touchingPairs = touching;
    }
}

} // namespace kr::sim
