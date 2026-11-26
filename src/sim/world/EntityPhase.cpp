// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// ADR-003 phase 5: fire presses spawn test entities, then every entity moves and collides. Ported from spike S1's
// phaseEntities. M1 hits are events only (EntityHitKart): damage arrives with M3's weapons, and the wind-up and the
// kinds beyond the four test ones come with them.
#include "core/FpEnv.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/Phases.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/world/EntityCollision.hpp"
#include "sim/world/EntityState.hpp"
#include "sim/world/EntityStore.hpp"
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
struct PhaseContext {
    const PhysicsWorld& world;
    const HandlingDef& handling;
    WorldState& state;
    std::span<const KartScratch, kMaxKarts> scratch;
    EventBuffer& events;
    StepDiagnostics& diag;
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

// A projectile: gravity, then one swept move against the arena and the karts. Returns true when it was removed.
bool stepProjectile(PhaseContext& c, std::size_t index)
{
    EntityState& e = c.state.entities[index];
    const EntityKindDef& def = kindDef(e.kind);
    const EntityId id{e.id};

    core::Vec3 p = e.position;
    core::Vec3 v = e.velocity;
    v.y -= gravityOf(def, c.handling) * kDt;
    const core::Vec3 move = v * kDt;

    // The arena: the first blocking hit, which is one whose surface faces against the motion. The cast lists its hits
    // by fraction, so the first that blocks is the earliest. A surface the sphere is leaving does not block.
    float arenaFraction = kNoArenaHit;
    core::Vec3 arenaNormal{0.0f, 1.0f, 0.0f};
    c.world.castSphere(def.radius, p, move, c.arenaHits);
    c.diag.hitOverflow += static_cast<uint32_t>(c.arenaHits.overflow);
    for (int i = 0; i < c.arenaHits.count; ++i) {
        const QueryHit& hit = c.arenaHits.hits[static_cast<std::size_t>(i)];
        if (dot(hit.normal, move) < 0.0f) {
            arenaFraction = hit.fraction;
            arenaNormal = hit.normal;
            break;
        }
    }

    // The karts: the earliest of them, which beats the arena when it is no later.
    std::array<EntityKartHit, kMaxKarts> kartHits;
    const int kartHitCount =
        sweepEntityVsKarts(p, move, def.radius, c.handling, c.state.karts, c.scratch, seatToIgnore(e, def), kartHits);
    if (kartHitCount > 0 && kartHitWinsOverArena(kartHits[0].fraction, arenaFraction)) {
        reportKartHit(c, e, kartHits[0].seat);
        if (!def.bouncesOffArena) {
            return removeEntity(c, id);
        }
    }

    if (arenaFraction <= 1.0f) {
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

// One entity's tick, by its kind's class. Returns true when it was removed.
bool stepEntity(PhaseContext& c, std::size_t index)
{
    switch (kindDef(c.state.entities[index].kind).cls) {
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
                  DamageList* /*damage*/)
{
    assert(core::simFpStateActive());
    assert(w.entityCount <= kMaxEntities);
    PhaseContext context{world, h, w, scratch, events, diag, {}};
    // By index, in id order. A removal moves the next entity into the index, so the index stays put after one; a
    // pointer from findEntity would not survive it, and no entity is added while this runs.
    for (std::size_t i = 0; i < w.entityCount;) {
        if (!stepEntity(context, i)) {
            ++i;
        }
    }
}

} // namespace kr::sim
