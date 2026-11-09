// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/world/EntityCollision.hpp"

#include "core/FpEnv.hpp"
#include "core/Vec3.hpp"
#include "sim/world/Geometry.hpp"

#include <cassert>
#include <cstddef>

namespace kr::sim {

int sweepEntityVsKarts(core::Vec3 start, core::Vec3 delta, float radius, const HandlingDef& h,
                       std::span<const KartState, kMaxKarts> karts, std::span<const KartScratch, kMaxKarts> scratch,
                       uint8_t ignoreSeat, std::span<EntityKartHit, kMaxKarts> out)
{
    assert(core::simFpStateActive());
    int count = 0;
    for (std::size_t seat = 0; seat < kMaxKarts; ++seat) {
        const KartState& kart = karts[seat];
        if (seat == ignoreSeat || !takesPartInEntityPhase(kart)) {
            continue;
        }
        // The kart's frame at the start of the tick: it moved by `back`, so in that frame the sphere moves by
        // delta - back towards a capsule that stands still where the kart began.
        const core::Vec3 back = kart.position - scratch[seat].startPosition;
        const Segment axis = kartSegment(h, kart);
        float t = 0.0f;
        if (!sweepSphereCapsule(start, delta - back, {axis.a - back, axis.b - back}, radius + h.chassisRadius, t)) {
            continue;
        }
        // A fraction outside [0, 1] can only come from a NaN: no real contact, and one that would break the sort.
        if (!(t >= 0.0f && t <= 1.0f)) {
            continue;
        }
        // Insertion sort by fraction alone. The seats come in ascending order and only a strictly later fraction is
        // passed over, so a tie keeps the lower seat first.
        int at = count++;
        while (at > 0 && out[static_cast<std::size_t>(at - 1)].fraction > t) {
            out[static_cast<std::size_t>(at)] = out[static_cast<std::size_t>(at - 1)];
            --at;
        }
        out[static_cast<std::size_t>(at)] = EntityKartHit{t, static_cast<uint8_t>(seat)};
    }
    return count;
}

} // namespace kr::sim
