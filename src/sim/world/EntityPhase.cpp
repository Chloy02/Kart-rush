// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// ADR-003 phase 5: fire presses spawn test entities, then every entity moves and collides. Ported from spike S1's
// phaseEntities. M1's test kinds report hits as events only (EntityHitKart). M3's weapon kinds take their own paths by
// kind (Task 3): the Tri-Rocket's wind-up and blast, and the Pocket Mine's fall and rest. They push DamageEntry values
// only when the step collects damage, and otherwise fly, fall and rest all the same.
#include "core/FpEnv.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/Phases.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/match/MatchPhases.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/EntityCollision.hpp"
#include "sim/world/EntityState.hpp"
#include "sim/world/EntityStore.hpp"
#include "sim/world/Geometry.hpp"
#include "sim/world/PhysicsWorld.hpp"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <span>

namespace kr::sim {

namespace {

// A fire press launches a TestRocket this far ahead of the kart's centre (just clear of its capsule, 1.0 m from the
// centre along the axis, plus the rocket's own 0.25 m), at this speed on top of the kart's own velocity. The most that
// can be is 35 + 56.6 m/s, inside the entity velocity range of the wire (finding 30).
constexpr float kTestRocketMuzzle = 1.5f;
constexpr float kTestRocketSpeed = 35.0f;

// A bouncer is put this far off the surface it bounced from, so that the next sweep does not start inside it (S1).
constexpr float kBounceSkin = 0.001f;

// An arena fraction that no hit can have: every cast fraction is in [0, 1].
constexpr float kNoArenaHit = 2.0f;

// What one call of stepEntities works on. `arenaHits` is the sweep's scratch, kept here so that it is built once.
// `damage` is null when the step collects no damage (combat off, or after the end).
struct PhaseContext {
    const PhysicsWorld& world;
    const HandlingDef& handling;
    WorldState& state;
    std::span<const KartScratch, kMaxKarts> scratch;
    EventBuffer& events;
    StepDiagnostics& diag;
    DamageList* damage;
    HitList arenaHits;
};

// A harmless-to-owner kind passes through its owner's kart, the others (a rocket) can hit it.
uint8_t seatToIgnore(const EntityState& e, const EntityKindDef& def)
{
    return def.harmlessToOwner ? e.ownerSeat : kNoSeat;
}

// How fast a kind falls. S1: a bouncer fell at half the kart's gravity and every other projectile at the handling's
// projectile gravity, which is 0, so a rocket flies straight. A trap and a deployable stand still.
float gravityOf(const EntityKindDef& def, const HandlingDef& h)
{
    if (def.gravityScale != 0.0f) {
        return def.gravityScale * h.gravity;
    }
    return def.cls == EntityClass::Projectile ? h.projectileGravity : 0.0f;
}

// Removes the entity (EntityDespawned, stamped with this tick) and says whether the store really lost it: the caller
// must not advance past an index that now holds the next entity, and must never loop on one that did not go.
bool removeEntity(PhaseContext& c, EntityId id)
{
    const uint32_t before = c.state.entityCount;
    despawnEntity(c.state, id, c.events);
    return c.state.entityCount != before;
}

// The entity hit a kart. It carries only the victim's seat: the wire's event is the seat and the entity id, and a
// Bouncer reports this without despawning, so the despawn's own event cannot stand in for it.
void reportKartHit(PhaseContext& c, const EntityState& e, uint8_t victim)
{
    c.events.push(SimEvent{c.state.tick, EventKind::EntityHitKart, victim, kNoSeat, 0, e.id});
}

// The end of every entity's tick, whatever its kind: the lifetime counts down and the kill height applies, each
// despawning it with EntityDespawned (one event, even if both hold). The decrement stops at 0 so that a state with a
// live entity of no lifetime left, which the store never makes, despawns at once instead of wrapping to 65,535.
// Returns true when the entity was removed.
bool endOfTick(PhaseContext& c, std::size_t index)
{
    EntityState& e = c.state.entities[index];
    if (e.ticksLeft > 0) {
        --e.ticksLeft;
    }
    if (e.ticksLeft == 0 || e.position.y < kEntityKillHeight) {
        return removeEntity(c, EntityId{e.id});
    }
    return false;
}

// The arena: the first blocking hit of a sphere moved from p by move, which is one whose surface faces against the
// motion. The cast lists its hits by fraction, so the first that blocks is the earliest. A surface the sphere is
// leaving does not block. Returns its fraction, and its normal in `normal`; kNoArenaHit when nothing blocks.
float firstArenaBlock(PhaseContext& c, float radius, core::Vec3 p, core::Vec3 move, core::Vec3& normal)
{
    c.world.castSphere(radius, p, move, c.arenaHits);
    c.diag.hitOverflow += static_cast<uint32_t>(c.arenaHits.overflow);
    for (int i = 0; i < c.arenaHits.count; ++i) {
        const QueryHit& hit = c.arenaHits.hits[static_cast<std::size_t>(i)];
        if (dot(hit.normal, move) < 0.0f) {
            normal = hit.normal;
            return hit.fraction;
        }
    }
    return kNoArenaHit;
}

// A Tri-Rocket's blast at `at` (D7), when the step collects damage: the kart it hit directly (or kNoSeat, for an
// arena hit) takes the full damage alone, then every other live kart but the owner whose chassis surface is within
// the splash radius takes the splash, in seat order. The karts are where this tick's earlier phases left them.
void rocketBlast(PhaseContext& c, const EntityState& e, core::Vec3 at, uint8_t direct)
{
    if (c.damage == nullptr) {
        return;
    }
    const WeaponDef& def = weaponDef(WeaponKind::TriRockets);
    if (direct != kNoSeat) {
        c.damage->push(DamageEntry{direct, e.ownerSeat, def.damage, DamageCause::Rocket, false});
    }
    for (std::size_t seat = 0; seat < kMaxKarts; ++seat) {
        const KartState& kart = c.state.karts[seat];
        if (seat == e.ownerSeat || seat == direct || !takesPartInEntityPhase(kart)) {
            continue;
        }
        if (distancePointSegment(at, kartSegment(c.handling, kart)) - c.handling.chassisRadius <= def.splashRadius) {
            c.damage->push(
                DamageEntry{static_cast<uint8_t>(seat), e.ownerSeat, def.splashDamage, DamageCause::Rocket, false});
        }
    }
}

// A projectile: gravity, then one swept move against the arena and the karts. Returns true when it was removed.
// A Tri-Rocket (kind Rocket) blasts where it stops; the test kinds only report.
bool stepProjectile(PhaseContext& c, std::size_t index)
{
    EntityState& e = c.state.entities[index];
    const EntityKindDef& def = kindDef(e.kind);
    const EntityId id{e.id};
    const bool rocket = e.kind == EntityKind::Rocket;

    core::Vec3 p = e.position;
    core::Vec3 v = e.velocity;
    v.y -= gravityOf(def, c.handling) * kDt;
    const core::Vec3 move = v * kDt;

    core::Vec3 arenaNormal{0.0f, 1.0f, 0.0f};
    const float arenaFraction = firstArenaBlock(c, def.radius, p, move, arenaNormal);

    // The karts: the earliest of them, which beats the arena when it is no later.
    std::array<EntityKartHit, kMaxKarts> kartHits;
    const int kartHitCount =
        sweepEntityVsKarts(p, move, def.radius, c.handling, c.state.karts, c.scratch, seatToIgnore(e, def), kartHits);
    if (kartHitCount > 0 && kartHitWinsOverArena(kartHits[0].fraction, arenaFraction)) {
        reportKartHit(c, e, kartHits[0].seat);
        if (rocket) {
            rocketBlast(c, e, p + move * kartHits[0].fraction, kartHits[0].seat);
        }
        if (!def.bouncesOffArena) {
            return removeEntity(c, id);
        }
    }

    if (arenaFraction <= 1.0f) {
        if (rocket) {
            rocketBlast(c, e, p + move * arenaFraction, kNoSeat);
        }
        if (!def.bouncesOffArena) {
            return removeEntity(c, id);
        }
        p += move * arenaFraction + arenaNormal * kBounceSkin;
        v -= arenaNormal * (2.0f * dot(v, arenaNormal));
        if (e.bounces < 255) { // saturates: a wrapped count would read as a bouncer that never bounced
            ++e.bounces;
        }
    } else {
        p += move;
    }
    e.position = p;
    e.velocity = v;
    return endOfTick(c, index);
}

// A trap sits where it is and triggers on a kart that sweeps across it, other than its owner's.
bool stepTrap(PhaseContext& c, std::size_t index)
{
    const EntityState& e = c.state.entities[index];
    const EntityKindDef& def = kindDef(e.kind);
    std::array<EntityKartHit, kMaxKarts> kartHits;
    const int kartHitCount = sweepEntityVsKarts(e.position, core::Vec3{}, def.radius, c.handling, c.state.karts,
                                                c.scratch, seatToIgnore(e, def), kartHits);
    if (kartHitCount > 0) {
        reportKartHit(c, e, kartHits[0].seat);
        return removeEntity(c, EntityId{e.id});
    }
    return endOfTick(c, index);
}

// D6: an arming Tri-Rocket rides its owner's muzzle, unswept, while its wind-up (aux) lasts: 6 ticks, the press tick's
// included. In the tick after, it launches from the muzzle along the owner's forward at the weapon's speed plus the
// owner's velocity, and flies that same tick. The owner's life does not matter: the press happened. But first the
// way it rode unswept, from the owner's centre to the muzzle, is swept: the muzzle is 0.5 m past the capsule's nose,
// so behind a wall the nose touches, and a rocket blocked on that way blasts there, as an arena hit (review I1).
bool stepArmingRocket(PhaseContext& c, std::size_t index)
{
    EntityState& e = c.state.entities[index];
    assert(e.ownerSeat < kMaxKarts);
    const KartState& owner = c.state.karts[e.ownerSeat];
    e.position = muzzle(owner);
    if (e.aux > 0) {
        --e.aux;
        return endOfTick(c, index);
    }
    const core::Vec3 toMuzzle = e.position - owner.position;
    core::Vec3 normal;
    const float blocked = firstArenaBlock(c, kindDef(e.kind).radius, owner.position, toMuzzle, normal);
    if (blocked <= 1.0f) {
        rocketBlast(c, e, owner.position + toMuzzle * blocked, kNoSeat);
        return removeEntity(c, EntityId{e.id});
    }
    e.velocity =
        core::rotate(owner.orientation, core::Vec3{0.0f, 0.0f, 1.0f}) * weaponDef(WeaponKind::TriRockets).speed +
        owner.velocity;
    e.flags = static_cast<uint8_t>(e.flags & ~kEntityArming);
    return stepProjectile(c, index);
}

// A Pocket Mine. Until it rests it falls, swept against the arena and the karts; it rests, with velocity 0 and
// kEntityResting, where it first touches the arena, and from then on its state stays as it is (only ticksLeft runs,
// which the wire predicts). The first kart it touches other than its owner's sets it off: EntityHitKart, the mine's
// damage when the step collects it, and the mine is gone. In its drop tick, the way from the owner's centre to the drop
// point is swept first: the point is 0.6 m past the capsule's tail, so behind a wall the tail touches, and a mine
// blocked on that way drops there instead, just clear of the wall (review I1). dropMine has no arena to ask.
bool stepMine(PhaseContext& c, std::size_t index)
{
    EntityState& e = c.state.entities[index];
    const EntityKindDef& def = kindDef(e.kind);
    const bool resting = (e.flags & kEntityResting) != 0;
    core::Vec3 move{};
    float arenaFraction = kNoArenaHit;
    if (!resting) {
        if (e.spawnTick == c.state.tick) { // dropped this tick: only dropMine makes a mine
            assert(e.ownerSeat < kMaxKarts);
            const core::Vec3 centre = c.state.karts[e.ownerSeat].position;
            const core::Vec3 toDrop = e.position - centre;
            core::Vec3 normal;
            const float blocked = firstArenaBlock(c, def.radius, centre, toDrop, normal);
            if (blocked <= 1.0f) {
                e.position = centre + toDrop * blocked + normal * kBounceSkin;
            }
        }
        e.velocity.y -= gravityOf(def, c.handling) * kDt;
        move = e.velocity * kDt;
        core::Vec3 normal;
        arenaFraction = firstArenaBlock(c, def.radius, e.position, move, normal);
    }

    std::array<EntityKartHit, kMaxKarts> kartHits;
    const int kartHitCount = sweepEntityVsKarts(e.position, move, def.radius, c.handling, c.state.karts, c.scratch,
                                                seatToIgnore(e, def), kartHits);
    if (kartHitCount > 0 && kartHitWinsOverArena(kartHits[0].fraction, arenaFraction)) {
        const uint8_t victim = kartHits[0].seat;
        reportKartHit(c, e, victim);
        if (c.damage != nullptr) {
            c.damage->push(
                DamageEntry{victim, e.ownerSeat, weaponDef(WeaponKind::PocketMines).damage, DamageCause::Mine, false});
        }
        return removeEntity(c, EntityId{e.id});
    }

    if (arenaFraction <= 1.0f) {
        e.position += move * arenaFraction;
        e.velocity = core::Vec3{};
        e.flags = static_cast<uint8_t>(e.flags | kEntityResting);
    } else {
        e.position += move;
    }
    return endOfTick(c, index);
}

// One entity's tick: M3's weapon kinds by kind, M1's test kinds by their class. Returns true when it was removed.
bool stepEntity(PhaseContext& c, std::size_t index)
{
    const EntityState& e = c.state.entities[index];
    if (e.kind == EntityKind::Rocket && (e.flags & kEntityArming) != 0) {
        return stepArmingRocket(c, index); // a launched one is a projectile, below
    }
    if (e.kind == EntityKind::Mine) {
        return stepMine(c, index);
    }
    switch (kindDef(e.kind).cls) {
    case EntityClass::Projectile:
        return stepProjectile(c, index);
    case EntityClass::Trap:
        return stepTrap(c, index);
    case EntityClass::Deployable:
        break; // inert in M1 (TestTurret): it only ages
    }
    return endOfTick(c, index);
}

} // namespace

void fireTestLaunchers(WorldState& w, std::span<const InputCmd, kMaxKarts> inputs, EventBuffer& events)
{
    assert(core::simFpStateActive());
    for (std::size_t seat = 0; seat < kMaxKarts; ++seat) {
        const KartState& kart = w.karts[seat];
        if (!takesPartInEntityPhase(kart) || (inputs[seat].buttons & kFirePressed) == 0) {
            continue;
        }
        const core::Vec3 forward = core::rotate(kart.orientation, core::Vec3{0.0f, 0.0f, 1.0f});
        SpawnRequest request;
        request.kind = EntityKind::TestRocket;
        request.ownerSeat = static_cast<uint8_t>(seat);
        request.position = kart.position + forward * kTestRocketMuzzle;
        request.velocity = forward * kTestRocketSpeed + kart.velocity;
        // The owner's cap evicts its oldest rocket, so a spawn is never refused here, and the caller's events carry the
        // eviction.
        static_cast<void>(spawnEntity(w, request, events));
    }
}

void stepEntities(const PhysicsWorld& world, const HandlingDef& h, WorldState& w,
                  std::span<const KartScratch, kMaxKarts> scratch, EventBuffer& events, StepDiagnostics& diag,
                  DamageList* damage)
{
    assert(core::simFpStateActive());
    assert(w.entityCount <= kMaxEntities);
    PhaseContext context{world, h, w, scratch, events, diag, damage, {}};
    // By index, in id order. A removal moves the next entity into the index, so the index stays put after one; a
    // pointer from findEntity would not survive it, and no entity is added while this runs.
    for (std::size_t i = 0; i < w.entityCount;) {
        if (!stepEntity(context, i)) {
            ++i;
        }
    }
}

} // namespace kr::sim
