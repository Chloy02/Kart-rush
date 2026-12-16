// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Sentry turret (M6 D15, Task 11). deploySentry only spawns it, 2 m behind the kart (the bookkeeping is
// fireWeapons'). stepSentry, from the entity phase's Deployable branch, lets it fall until it first touches the arena,
// where it rests for good; resting, it fires a round every roundTicks at the nearest live enemy of its owner within
// range and in sight. Rounds are entries, not entities, and emit no event, like the Stinger's; the turret cannot be
// destroyed, and only its lifetime (the entity phase's) ends it.
#include "core/FpEnv.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/match/MatchPhases.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/EntityCollision.hpp"
#include "sim/world/EntityStore.hpp"
#include "sim/world/PhysicsWorld.hpp"

#include <array>
#include <cassert>
#include <cstddef>

namespace kr::sim {

namespace {

constexpr float kDeployBehind = 2.0f; // m behind the kart's centre (D15)
constexpr float kEyeHeight = 0.6f;    // the sight's origin above the turret's centre (D15)
constexpr float kSightRadius = 0.05f; // the Stinger's thin sphere
constexpr float kSkin = 0.001f;       // put this far off a surface that stopped it, as EntityPhase's bouncers
constexpr float kNoBlock = 2.0f;      // no cast fraction is this: they are all in [0, 1]

// The first hit of a sphere moved from p by move whose surface faces against the motion, as EntityPhase's
// firstArenaBlock: its fraction, and its normal in `normal`; kNoBlock when nothing blocks.
[[nodiscard]] float firstBlock(const PhysicsWorld& world, float radius, core::Vec3 p, core::Vec3 move,
                               core::Vec3& normal)
{
    HitList hits;
    world.castSphere(radius, p, move, hits);
    for (int i = 0; i < hits.count; ++i) {
        const QueryHit& hit = hits.hits[static_cast<std::size_t>(i)];
        if (core::dot(hit.normal, move) < 0.0f) {
            normal = hit.normal;
            return hit.fraction;
        }
    }
    return kNoBlock;
}

// The nearest live kart other than `owner` within `range` of `eye`, centre to eye, that the eye sees: kNoSeat when
// none. An exact tie of distances keeps seat order, as the Stinger's (the state is const: no PCG to draw from).
[[nodiscard]] uint8_t nearestInSight(const PhysicsWorld& world, const WorldState& w, uint8_t owner, core::Vec3 eye,
                                     float range)
{
    struct Candidate {
        float dist;
        uint8_t seat;
    };
    std::array<Candidate, kMaxKarts> candidates{};
    std::size_t count = 0;
    for (std::size_t t = 0; t < w.karts.size(); ++t) {
        const KartState& k = w.karts[t];
        if (t == owner || !takesPartInEntityPhase(k)) {
            continue;
        }
        const float dist = core::length(k.position - eye);
        if (dist <= range) { // a NaN fails
            std::size_t i = count++;
            for (; i > 0 && candidates[i - 1].dist > dist; --i) {
                candidates[i] = candidates[i - 1];
            }
            candidates[i] = {dist, static_cast<uint8_t>(t)};
        }
    }
    HitList hits;
    for (std::size_t i = 0; i < count; ++i) {
        const uint8_t seat = candidates[i].seat;
        world.castSphere(kSightRadius, eye, w.karts[seat].position - eye, hits);
        if (hits.count == 0) { // the cast ends at the target's centre, so any arena hit is in front of it
            return seat;
        }
    }
    return kNoSeat;
}

} // namespace

// Still, and not resting yet, with aux 0: ready to fire once it rests. The deploy point is not checked here, with no
// arena to ask: stepSentry does it in this same tick (as dropMine and stepMine; review I1).
void deploySentry(WorldState& w, uint8_t seat, EventBuffer& events)
{
    assert(core::simFpStateActive());
    const KartState& k = w.karts[seat];
    SpawnRequest request;
    request.kind = EntityKind::Sentry;
    request.ownerSeat = seat;
    request.position = k.position - core::rotate(k.orientation, core::Vec3{0.0f, 0.0f, 1.0f}) * kDeployBehind;
    static_cast<void>(spawnEntity(w, request, events)); // the cap of 1 evicts the owner's older turret
}

void stepSentry(const PhysicsWorld& world, const HandlingDef& h, const WorldState& w, EntityState& e,
                DamageList* damage)
{
    assert(core::simFpStateActive());
    const EntityKindDef& def = kindDef(e.kind);
    if ((e.flags & kEntityResting) == 0) {
        if (e.spawnTick == w.tick) {
            // Deployed this tick: the deploy point is 1 m past the capsule's tail, so behind a wall the tail touches.
            // One blocked on the way from the owner's centre is put just clear of the wall instead (review I1).
            assert(e.ownerSeat < kMaxKarts);
            const core::Vec3 centre = w.karts[e.ownerSeat].position;
            const core::Vec3 toDeploy = e.position - centre;
            core::Vec3 normal;
            const float blocked = firstBlock(world, def.radius, centre, toDeploy, normal);
            if (blocked <= 1.0f) {
                e.position = centre + toDeploy * blocked + normal * kSkin;
            }
        }
        e.velocity.y -= def.gravityScale * h.gravity * kDt;
        const core::Vec3 move = e.velocity * kDt;
        core::Vec3 normal;
        const float fraction = firstBlock(world, def.radius, e.position, move, normal);
        if (fraction > 1.0f) {
            e.position += move;
            return;
        }
        e.position += move * fraction; // it rests where it first touches, from this tick on
        e.velocity = core::Vec3{};
        e.flags = static_cast<uint8_t>(e.flags | kEntityResting);
    }
    // aux counts down to the next round; at 0 it fires as soon as a target shows. The timing is the same whether or
    // not the step collects damage, so the state never depends on it.
    if (e.aux > 0) {
        --e.aux;
    }
    if (e.aux > 0) {
        return;
    }
    const WeaponDef& gun = weaponDef(WeaponKind::Sentry);
    const uint8_t victim =
        nearestInSight(world, w, e.ownerSeat, e.position + core::Vec3{0.0f, kEyeHeight, 0.0f}, gun.range);
    if (victim == kNoSeat) {
        return;
    }
    e.aux = gun.roundTicks;
    if (damage != nullptr) {
        damage->push({victim, e.ownerSeat, gun.damage, DamageCause::Sentry, false});
    }
}

} // namespace kr::sim
