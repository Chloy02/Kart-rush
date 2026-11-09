// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Entities against karts (ADR-002's entity-collision module, ADR-003 phase 5), ported from spike S1's phaseEntities:
// a swept sphere against every live kart's chassis capsule, brute force. It is plain maths on our own types, with no
// Jolt, and a hot-path internal: it asserts the simulation's MXCSR (core::simFpStateActive) rather than set it, so a
// test or tool that calls it holds a core::ScopedSimFpState itself.
#pragma once

#include "core/Vec3.hpp"
#include "sim/Phases.hpp"
#include "sim/SimTypes.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"

#include <cstdint>
#include <span>

namespace kr::sim {

// Below this height (m) an entity is gone, so that a falling one never leaves the wire's position range (m18).
inline constexpr float kEntityKillHeight = -100.0f;

// Whether a kart takes part in the entity phase, as a target and as a shooter: it is in the match and driving (S1's
// liveKart). A wrecked kart is neither hit nor fires.
[[nodiscard]] constexpr bool takesPartInEntityPhase(const KartState& k)
{
    return k.active != 0 && k.life == LifeState::Driving;
}

// One kart a sweep touched: how far along the sweep it did (0 to 1), and which seat.
struct EntityKartHit {
    float fraction = 0;
    uint8_t seat = kNoSeat;
};

// Sweeps a sphere of `radius` from `start` by `delta` against the chassis capsule of every live kart (active and
// Driving), skipping `ignoreSeat` (kNoSeat skips none), and writes the hits into `out`, sorted by (fraction, seat).
// Returns how many there are, at most kMaxKarts; entries from there on are not results.
//
// Karts move too, so each capsule is tested in its own frame at the start of the tick: the sphere's motion relative to
// the kart is delta minus how far the kart travelled (position minus scratch.startPosition), against the capsule moved
// back by the same amount. Rotation within the tick is ignored, as in S1. A sphere that starts inside a capsule gives
// fraction 0 exactly. The seats are visited in order and equal fractions keep that order, so the sort needs no
// tie-break of its own and nothing depends on how the karts are numbered but the seats themselves.
[[nodiscard]] int sweepEntityVsKarts(core::Vec3 start, core::Vec3 delta, float radius, const HandlingDef& h,
                                     std::span<const KartState, kMaxKarts> karts,
                                     std::span<const KartScratch, kMaxKarts> scratch, uint8_t ignoreSeat,
                                     std::span<EntityKartHit, kMaxKarts> out);

// The merge of a kart hit with an arena hit on one sweep: the earlier fraction wins, and a tie goes to the kart (a hit
// on a kart is the more important event). Pass the arena's fraction as anything above 1 when the sweep met no arena.
[[nodiscard]] constexpr bool kartHitWinsOverArena(float kartFraction, float arenaFraction)
{
    return kartFraction <= arenaFraction;
}

} // namespace kr::sim
