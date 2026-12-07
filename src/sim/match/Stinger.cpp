// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Stinger's rounds (M3 Task 4): a hitscan lock and D4's integer dither. Rounds are not entities and emit no event;
// the entry a locked round pushes is how presentation finds its target (lastAttacker, I4).
#include "core/FpEnv.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/match/MatchPhases.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/EntityCollision.hpp"
#include "sim/world/PhysicsWorld.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>

namespace kr::sim {

namespace {

// The line of sight is a thin sphere: the wheel probe's 0.30 m one would graze slopes (review minor 8).
constexpr float kSightRadius = 0.05f;

// f, a round's damage in 1/256 HP at `dist` m: the full damage up to fullDamageRange, then linear to falloffEnd256 at
// range (D4).
[[nodiscard]] int falloff256(const WeaponDef& def, float dist)
{
    const float full = 256.0f * static_cast<float>(def.damage);
    const float t = std::clamp((dist - def.fullDamageRange) / (def.range - def.fullDamageRange), 0.0f, 1.0f);
    return static_cast<int>(full + (static_cast<float>(def.falloffEnd256) - full) * t + 0.5f);
}

struct Candidate {
    float dist;
    uint8_t seat;
};

} // namespace

void fireStingerRound(const StepContext& ctx, const WorldState& w, uint8_t seat, uint8_t round, DamageList& damage)
{
    assert(core::simFpStateActive());
    const WeaponDef& def = weaponDef(WeaponKind::Stinger);
    const KartState& shooter = w.karts[seat];
    const core::Vec3 forward = core::rotate(shooter.orientation, core::Vec3{0.0f, 0.0f, 1.0f});

    // Every live enemy within range and the cone, nearest first, by distance from centre to centre. An exact tie of
    // distances keeps seat order: the state is const here, so there is no PCG to draw from, and such a tie is a
    // measure-zero geometry, not a same-tick contest for a box or a credit.
    std::array<Candidate, kMaxKarts> candidates{};
    std::size_t count = 0;
    for (std::size_t t = 0; t < w.karts.size(); ++t) {
        const KartState& k = w.karts[t];
        if (t == seat || !takesPartInEntityPhase(k)) {
            continue;
        }
        const core::Vec3 d = k.position - shooter.position;
        const float dist = core::length(d);
        if (dist <= def.range && core::dot(forward, d) >= def.coneCos * dist) { // a NaN fails both
            std::size_t i = count++;
            for (; i > 0 && candidates[i - 1].dist > dist; --i) {
                candidates[i] = candidates[i - 1];
            }
            candidates[i] = {dist, static_cast<uint8_t>(t)};
        }
    }

    // From the chassis centre, which the cone measures from too, not the muzzle: that is 0.5 m past the capsule's nose,
    // so behind a wall the nose touches (review I1). The chassis is no arena body, so the cast cannot meet it.
    const core::Vec3 from = shooter.position;
    HitList hits;
    for (std::size_t i = 0; i < count; ++i) {
        const Candidate& c = candidates[i];
        ctx.world.castSphere(kSightRadius, from, w.karts[c.seat].position - from, hits);
        if (hits.count > 0) {
            continue; // the cast ends at the target's centre, so any arena hit is in front of it
        }
        // D4: round n deals floor((n + 1)·f) − floor(n·f), in 1/256; it averages f exactly, with no RNG and no state.
        const int f = falloff256(def, c.dist);
        const int amount = (round + 1) * f / 256 - round * f / 256;
        damage.push({c.seat, seat, static_cast<uint8_t>(amount), DamageCause::Stinger, false}); // even a 0 (I4)
        return;
    }
}

} // namespace kr::sim
