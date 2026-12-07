// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Loot boxes (M3 Task 7; D11 and the rules table): arena fixtures, not entities (ADR-004). Box i stands at the arena's
// lootPoints()[i]; its whole state is MatchState::lootReadyTick[i].
#include "core/FpEnv.hpp"
#include "core/Rng.hpp"
#include "core/Vec3.hpp"
#include "sim/match/MatchPhases.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/EntityCollision.hpp"
#include "sim/world/PhysicsWorld.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <span>

namespace kr::sim {

namespace {

// The weighted roll (D11): r uniform below the weights' sum, then the kind whose share of that range holds r. None is
// never rolled, whatever its weight.
[[nodiscard]] WeaponKind rollWeapon(const MatchRules& rules, core::Rng& rng)
{
    uint32_t sum = 0;
    for (int kind = 1; kind < kWeaponKinds; ++kind) {
        sum += rules.lootWeights[static_cast<std::size_t>(kind)];
    }
    assert(sum > 0);
    uint32_t r = rng.nextBelow(sum);
    for (int kind = 1; kind < kWeaponKinds - 1; ++kind) {
        const uint8_t weight = rules.lootWeights[static_cast<std::size_t>(kind)];
        if (r < weight) {
            return static_cast<WeaponKind>(kind);
        }
        r -= weight;
    }
    return static_cast<WeaponKind>(kWeaponKinds - 1);
}

} // namespace

void stepLoot(const StepContext& ctx, WorldState& w, EventBuffer& events)
{
    assert(core::simFpStateActive());
    // Every tick, after the end too (review minor 1): a box whose ready tick has come is written as 0, so a non-zero
    // ready tick is never earlier than the state's own tick.
    for (uint32_t& ready : w.match.lootReadyTick) {
        if (ready != 0 && w.tick >= ready) {
            ready = 0;
        }
    }
    const MatchRules& rules = rulesOf(ctx);
    if (matchOver(w, rules)) {
        return; // D3: no pickups after the end
    }
    const float reachSq = rules.lootPickupRadius * rules.lootPickupRadius;
    const std::span<const core::Vec3> points = ctx.world.lootPoints();
    // PhysicsWorld asserts at most 16 points in debug only; a release build must still never write past the block.
    const std::size_t boxes = std::min(points.size(), w.match.lootReadyTick.size());
    for (std::size_t box = 0; box < boxes; ++box) {
        if (w.match.lootReadyTick[box] != 0) {
            continue;
        }
        // Contenders, in seat order: live, empty-handed (a spent weapon still blocks, D5), chassis centre within reach.
        std::array<uint8_t, kMaxKarts> contenders{};
        uint32_t count = 0;
        for (std::size_t seat = 0; seat < w.karts.size(); ++seat) {
            const KartState& k = w.karts[seat];
            if (takesPartInEntityPhase(k) && k.weapon == static_cast<uint8_t>(WeaponKind::None) &&
                core::lengthSq(k.position - points[box]) <= reachSq) {
                contenders[count++] = static_cast<uint8_t>(seat);
            }
        }
        if (count == 0) {
            continue;
        }
        // A contested box is a draw from the sim's PCG stream, never the lower seat (ADR-004); then the weapon roll.
        core::Rng rng = core::Rng::fromRaw(w.rngState, w.rngInc);
        const uint8_t seat = contenders[count == 1 ? 0 : rng.nextBelow(count)];
        const WeaponKind kind = rollWeapon(rules, rng);
        w.rngState = rng.state();
        w.rngInc = rng.increment();

        KartState& k = w.karts[seat];
        k.weapon = static_cast<uint8_t>(kind);
        k.ammo = weaponDef(kind).ammo;
        k.weaponCooldown = 0;
        // Away in the states of ticks tick + 1 to tick + lootRespawnTicks, ready again in the next.
        w.match.lootReadyTick[box] = w.tick + 1 + rules.lootRespawnTicks;
        events.push(
            {w.tick, EventKind::LootPicked, seat, kNoSeat, static_cast<uint8_t>(kind), static_cast<uint32_t>(box)});
    }
}

} // namespace kr::sim
