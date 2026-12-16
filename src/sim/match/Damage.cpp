// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Two-phase damage, wrecks and credit (M3 Task 6; ADR-004's two phases). wreckKart and chooseRespawnPoints are shared
// with MatchFlow.cpp's void deaths, which declares them again: MatchPhases.hpp is Task 1's header (wave A's contract
// rule), so they have no header of their own.
#include "core/FpEnv.hpp"
#include "core/Rng.hpp"
#include "core/Vec3.hpp"
#include "sim/match/MatchPhases.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/EntityCollision.hpp"
#include "sim/world/PhysicsWorld.hpp"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace kr::sim {

namespace {

// One attacker's hits on one victim this tick: the sum, whether any was lethal, and its strongest entry, whose cause
// a wreck reports.
struct Hits {
    bool any = false, lethal = false;
    int amount = 0;
    DamageEntry best{};
};

// Whether (lethalA, amountA) is more damage than (lethalB, amountB): a lethal hit counts as the most.
[[nodiscard]] bool moreDamage(bool lethalA, int amountA, bool lethalB, int amountB)
{
    return lethalA != lethalB ? lethalA : amountA > amountB;
}

// One of n tied candidates, drawn from the sim's PCG stream, which advances in the world (ADR-004: never by seat).
[[nodiscard]] uint32_t drawTie(WorldState& w, uint32_t n)
{
    core::Rng rng = core::Rng::fromRaw(w.rngState, w.rngInc);
    const uint32_t pick = rng.nextBelow(n);
    w.rngState = rng.state();
    return pick;
}

[[nodiscard]] uint8_t plusOne(uint8_t v)
{
    return v < UINT8_MAX ? static_cast<uint8_t>(v + 1) : v;
}

} // namespace

// Wrecks `victim`: health 0, weapon and motion cleared, the rules' respawn delay; a death for it, and a point for
// `credited`, or with no credit (kNoSeat) a point off the victim, never below 0; and KartWrecked. Its spawn is
// chooseRespawnPoints', once every wreck of the tick is in.
void wreckKart(const MatchRules& rules, WorldState& w, uint8_t victim, uint8_t credited, DamageCause cause,
               EventBuffer& events)
{
    KartState& k = w.karts[victim];
    k.life = LifeState::Wrecked;
    k.health = 0;
    k.weapon = 0;
    k.ammo = 0;
    k.weaponCooldown = 0;
    k.freezeTicks = 0; // shattered, or past freezing (M6 D13); the timers skip a wreck, so it would stay
    k.velocity = {};
    k.angularVelocity = {};
    k.respawnTicks = rules.respawnTicks;
    SeatScore& seat = w.match.seats[victim];
    seat.deaths = plusOne(seat.deaths);
    if (credited < kMaxKarts) {
        w.match.seats[credited].score = plusOne(w.match.seats[credited].score);
    } else if (seat.score > 0) {
        --seat.score;
    }
    events.push({w.tick, EventKind::KartWrecked, victim, credited, static_cast<uint8_t>(cause), 0});
}

// D9: every kart in `wrecked` (a mask of seat bits) respawns at the spawn whose nearest live kart is farthest away,
// ties to the lower index. Called once the tick's wrecks are all in, so seat order never decides who counts as live;
// no wrecked kart is live, so the choice is the same for all of them.
void chooseRespawnPoints(const StepContext& ctx, WorldState& w, uint32_t wrecked)
{
    if (wrecked == 0) {
        return;
    }
    const std::array<SpawnPoint, kMaxKarts>& spawns = ctx.world.spawns();
    uint8_t best = 0;
    float bestNearest = -1.0f;
    for (std::size_t i = 0; i < spawns.size(); ++i) {
        float nearest = std::numeric_limits<float>::max(); // no live kart: every spawn ties, so spawn 0
        for (const KartState& k : w.karts) {
            if (takesPartInEntityPhase(k)) {
                const float d = core::lengthSq(spawns[i].ground - k.position);
                nearest = d < nearest ? d : nearest;
            }
        }
        if (nearest > bestNearest) {
            bestNearest = nearest;
            best = static_cast<uint8_t>(i);
        }
    }
    for (std::size_t seat = 0; seat < w.karts.size(); ++seat) {
        if (((wrecked >> seat) & 1u) != 0) {
            w.match.seats[seat].respawnPoint = best;
        }
    }
}

void applyDamage(const MatchRules& rules, const StepContext& ctx, WorldState& w, DamageList& damage,
                 EventBuffer& events)
{
    assert(core::simFpStateActive());
    if (matchOver(w, rules)) {
        return; // D3: no damage after the end
    }
    // Phase one: every entry of the tick, gathered by victim and attacker. Nothing is written yet.
    std::array<std::array<Hits, kMaxKarts>, kMaxKarts> hits{};
    std::array<bool, kMaxKarts> frosted{}; // a Frost entry among the victim's (M6 D13)
    for (uint32_t i = 0; i < damage.count; ++i) {
        const DamageEntry& e = damage.items[i];
        if (e.victim >= kMaxKarts || e.attacker >= kMaxKarts || e.victim == e.attacker) {
            continue; // no seat out of range, and no self-damage (D7)
        }
        const KartState& victim = w.karts[e.victim];
        if (!takesPartInEntityPhase(victim) || victim.invulnTicks > 0 || overdriveActive(victim)) {
            continue; // a shield, or Overdrive (M6 D14), beats any damage, and gives no credit
        }
        Hits& h = hits[e.victim][e.attacker];
        if (!h.any || moreDamage(e.lethal, e.amount, h.best.lethal, h.best.amount)) {
            h.best = e;
        }
        h.any = true;
        h.lethal = h.lethal || e.lethal;
        h.amount += e.amount;
        frosted[e.victim] = frosted[e.victim] || e.cause == DamageCause::Frost;
    }
    // Phase two: each victim's sum at once. The top attacker is named even for 0 HP (I4); a tie is drawn.
    uint32_t wrecked = 0;
    for (uint8_t v = 0; v < kMaxKarts; ++v) {
        std::array<uint8_t, kMaxKarts> top{};
        uint32_t tied = 0;
        int total = 0;
        bool lethal = false;
        for (uint8_t a = 0; a < kMaxKarts; ++a) {
            const Hits& h = hits[v][a];
            if (!h.any) {
                continue;
            }
            total += h.amount;
            lethal = lethal || h.lethal;
            const Hits& lead = hits[v][top[0]];
            if (tied == 0 || moreDamage(h.lethal, h.amount, lead.lethal, lead.amount)) {
                top[0] = a;
                tied = 1;
            } else if (!moreDamage(lead.lethal, lead.amount, h.lethal, h.amount)) {
                top[tied++] = a;
            }
        }
        if (tied == 0) {
            continue;
        }
        const uint8_t attacker = top[tied > 1 ? drawTie(w, tied) : 0];
        KartState& k = w.karts[v];
        k.lastAttacker = static_cast<int8_t>(attacker);
        k.lastAttackTick = w.tick;
        // M6 D13: a kart frozen at the start of 5c shatters at any entry, a bump's 0 included. A surviving one that
        // took a Frost entry freezes.
        const bool shatters = frozen(k);
        if (!shatters && !lethal && total < k.health) {
            k.health = static_cast<uint8_t>(k.health - total);
            if (frosted[v]) {
                k.freezeTicks = weaponDef(WeaponKind::FrostBlaster).freezeTicks;
            }
            continue;
        }
        wreckKart(rules, w, v, attacker, shatters ? DamageCause::Shatter : hits[v][attacker].best.cause, events);
        wrecked |= 1u << v;
    }
    chooseRespawnPoints(ctx, w, wrecked);
}

} // namespace kr::sim
