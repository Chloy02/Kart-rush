// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The velocity response to a chassis sweep's arena contacts (ADR-003 phase 3, and the swept separations of phase 4):
// the walls take no tangential friction, cost a little speed on a hard hit, and push the kart away. Ported from S1's
// respondToContacts.
#include "core/FpEnv.hpp"
#include "core/Vec3.hpp"
#include "sim/Phases.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>

namespace kr::sim {

namespace {

// A surface whose normal is this far from level is a wall; a flatter one is a floor, a ramp or a ceiling.
constexpr float kWallMaxNormalY = 0.7f;
// A wall hit at or below this closing speed (m/s) is a graze: it takes no penalty and no push.
constexpr float kMinImpactSpeed = 1.0f;
// The speed (m/s) at which the wall penalty reaches its full size.
constexpr float kFullPenaltyImpact = 10.0f;

} // namespace

void respondToArenaContacts(const HandlingDef& h, KartState& kart, const SweepResult& sweep, bool impactResponse)
{
    assert(core::simFpStateActive());
    core::Vec3 v = kart.velocity;
    bool wall = false;
    // Each contact acts on the velocity the one before left, so the sweep's sorted order is part of the result. A
    // contactCount beyond the array can only come from a bad double: clamp it rather than read past the end.
    const int count = std::clamp(sweep.contactCount, 0, kMaxSweepContacts);
    for (int c = 0; c < count; ++c) {
        const core::Vec3 n = sweep.contacts[static_cast<size_t>(c)].normal;
        const float vn = core::dot(v, n);
        if (vn >= 0.0f) {
            continue; // already moving away from it, or along it
        }
        v -= n * vn;
        if (std::fabs(n.y) < kWallMaxNormalY) {
            wall = true;
            const float impact = -vn;
            if (impactResponse && impact > kMinImpactSpeed) {
                v *= 1.0f - h.wallPenalty * std::min(1.0f, impact / kFullPenaltyImpact);
                // A wall's normal has a horizontal part of at least 0.71 when it is a unit vector. A degenerate one
                // with none gives no push (normalized returns zero) instead of a NaN.
                const core::Vec3 away = core::normalized(core::Vec3{n.x, 0.0f, n.z});
                v += away * std::min(h.wallPushMax, h.wallPushAway * impact);
            }
        } else {
            // A floor, a ramp or a ceiling: the normal part is removed and nothing else happens. The flag keeps S1's
            // name and meaning for whatever is not a wall.
            kart.flags = static_cast<uint8_t>(kart.flags | kChassisGround);
        }
    }
    if (wall) {
        kart.flags = static_cast<uint8_t>(kart.flags | kWallContact);
    }
    kart.velocity = v;
}

} // namespace kr::sim
