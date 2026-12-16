// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Respawns and void deaths (M3 Task 6; D9, D12), and the every-tick clean-up of review minor 1.
#include "core/FpEnv.hpp"
#include "sim/match/MatchPhases.hpp"
#include "sim/world/ArenaFeatures.hpp"
#include "sim/world/EntityCollision.hpp"
#include "sim/world/PhysicsWorld.hpp"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>

namespace kr::sim {

// Defined in Damage.cpp, and declared again here with no header (MatchPhases.hpp is Task 1's; see Damage.cpp).
void wreckKart(const MatchRules& rules, WorldState& w, uint8_t victim, uint8_t credited, DamageCause cause,
               EventBuffer& events);
void chooseRespawnPoints(const StepContext& ctx, WorldState& w, uint32_t wrecked);

void stepMatchFlow(const StepContext& ctx, WorldState& w, EventBuffer& events)
{
    assert(core::simFpStateActive());
    const MatchRules& rules = rulesOf(ctx);
    const std::array<SpawnPoint, kMaxKarts>& spawns = ctx.world.spawns();
    if (!matchOver(w, rules)) {
        // Void deaths first (D12; fellOut, so a hazard too, M6 D4): wrecked, not re-placed, even through a shield;
        // credited to an attack at most attackCreditTicks old. They come before the countdown so that, like phase 5c's
        // wrecks, their delay starts counting in their own tick: a kart wrecked in T drives again in T + respawnTicks.
        uint32_t wrecked = 0;
        for (std::size_t seat = 0; seat < w.karts.size(); ++seat) {
            const KartState& k = w.karts[seat];
            if (takesPartInEntityPhase(k) && fellOut(ctx.world.features(), k)) {
                const bool credited = k.lastAttacker >= 0 && w.tick - k.lastAttackTick <= rules.attackCreditTicks;
                wreckKart(rules, w, static_cast<uint8_t>(seat),
                          credited ? static_cast<uint8_t>(k.lastAttacker) : kNoSeat, DamageCause::Void, events);
                wrecked |= 1u << seat;
            }
        }
        chooseRespawnPoints(ctx, w, wrecked);
        // Respawns: at the spawn chosen at the wreck tick (D9), shielded. They emit nothing (D10).
        for (std::size_t seat = 0; seat < w.karts.size(); ++seat) {
            KartState& k = w.karts[seat];
            if (k.active == 0 || k.life != LifeState::Wrecked) {
                continue;
            }
            if (k.respawnTicks > 0) {
                --k.respawnTicks;
            }
            if (k.respawnTicks == 0) {
                placeAtSpawn(k, ctx.handling, spawns[w.match.seats[seat].respawnPoint]);
                k.invulnTicks = rules.shieldTicks;
            }
        }
    } else {
        // After the end nobody is wrecked or respawned (D3), but a kart that falls is put back on its seat's spawn, as
        // M1 does, so that its position never leaves the wire's range while the results show. No wreck, no score.
        for (std::size_t seat = 0; seat < w.karts.size(); ++seat) {
            KartState& k = w.karts[seat];
            if (takesPartInEntityPhase(k) && fellOut(ctx.world.features(), k)) {
                placeAtSpawn(k, ctx.handling, spawns[seat]);
            }
        }
    }
    // Every tick, after the end too (review minor 1): an attack older than the credit window is forgotten, so every
    // age the wire carries stays small. lastAttacker -1 always has lastAttackTick 0.
    for (KartState& k : w.karts) {
        if (k.active != 0 && k.lastAttacker >= 0 && w.tick - k.lastAttackTick > rules.attackCreditTicks) {
            k.lastAttacker = -1;
            k.lastAttackTick = 0;
        }
    }
}

} // namespace kr::sim
