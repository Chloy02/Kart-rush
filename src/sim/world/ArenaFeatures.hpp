// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The arena's features at run time (M6 D4-D6): hazards, jump pads and teleporters, from ArenaDef::features (the types
// are ArenaDef.hpp's). Each is judged on a live kart's centre by point-in-box, min inclusive and max exclusive on every
// axis. They hold no state and emit no events.
#pragma once

#include "core/Vec3.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/world/ArenaDef.hpp"

namespace kr::sim {

struct StepContext;
struct WorldState;

// The features' one box test: min inclusive, max exclusive, on each axis.
[[nodiscard]] constexpr bool inBox(core::Vec3 min, core::Vec3 max, core::Vec3 p)
{
    return p.x >= min.x && p.x < max.x && p.y >= min.y && p.y < max.y && p.z >= min.z && p.z < max.z;
}

// The first hazard, in list order, whose box holds p; nullptr if none does.
[[nodiscard]] const HazardBox* hazardAt(const ArenaFeatures& f, core::Vec3 p);

// The one fallen-out predicate (D4): the kart's centre is below kEntityKillHeight (a strict <), or in a hazard. It
// judges the position only; the caller asks it of live karts.
[[nodiscard]] bool fellOut(const ArenaFeatures& f, const KartState& k);

// Phase 6, after the timers and before the fallen-kart rules, with combat on or off: each live kart in seat order, a
// teleporter first (D6), else a pad if kGrounded (D5). Asserts the sim MXCSR. No events.
void stepArenaFeatures(const StepContext& ctx, WorldState& w);

} // namespace kr::sim
