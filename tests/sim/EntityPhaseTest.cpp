// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The entity phase (Task 13, ADR-003 phase 5, S1's phaseEntities): fire presses spawn test rockets, then every entity
// moves and collides against the arena and the karts. The arena is a flat floor with its top at y = 0, so that every
// expected number can be worked out by hand.
#include "core/FpEnv.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/Phases.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/EntityState.hpp"
#include "sim/world/EntityStore.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "support/MathTestSupport.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <span>
#include <vector>

using namespace kr::sim;
using kr::core::ScopedSimFpState;
using kr::core::Vec3;
using kr::test::nearlyEqual;

namespace {

constexpr uint64_t kSeed = 0x4B52;

// A square floor `half` m from its centre in x and z, 2 m thick, with its top face at y = 0.
ArenaDef floorArena(float half)
{
    ArenaDef arena;
    arena.name = "entity-phase floor";
    arena.parts.emplace_back(BoxPart{{0.0f, -1.0f, 0.0f}, {half, 1.0f, half}});
    return arena;
}

// A world, a floor to collide with and everything one call of the phase reads and writes. The floating-point state is
// the first member, so it is pinned before anything below it runs.
struct Rig {
    ScopedSimFpState fpState;
    HandlingDef h;
    PhysicsWorld world;
    WorldState w = emptyWorld(kSeed);
    std::array<KartScratch, kMaxKarts> scratch{};
    EventBuffer events;
    StepDiagnostics diag;

    explicit Rig(float floorHalf = 50.0f) : Rig(floorArena(floorHalf)) {}
    explicit Rig(const ArenaDef& arena) : world(arena, HandlingDef{}) {}

    // A kart on the floor at ride height, still, facing along +z unless told otherwise.
    void kart(std::size_t seat, Vec3 position, float yawRad = 0.0f, float speed = 0.0f)
    {
        placeKart(w.karts[seat], h, position, yawRad, speed);
        scratch[seat].startPosition = position;
    }

    // The kart moves by `by` within this tick, from where it began.
    void moveKart(std::size_t seat, Vec3 by)
    {
        scratch[seat].startPosition = w.karts[seat].position;
        w.karts[seat].position += by;
    }

    // Every kart that has not moved this tick starts it where it is.
    void restKarts()
    {
        for (std::size_t seat = 0; seat < kMaxKarts; ++seat) {
            scratch[seat].startPosition = w.karts[seat].position;
        }
    }

    // Spawns at the world's tick; the spawn's own event is not what a case is about, so it is cleared.
    EntityId spawn(EntityKind kind, uint8_t owner, Vec3 position, Vec3 velocity = {})
    {
        SpawnRequest r;
        r.kind = kind;
        r.ownerSeat = owner;
        r.position = position;
        r.velocity = velocity;
        const EntityId id = spawnEntity(w, r, events).id;
        events.clear();
        return id;
    }

    void step() { stepEntities(world, h, w, scratch, events, diag); }

    [[nodiscard]] const EntityState* find(EntityId id) const { return findEntity(w, id); }

    [[nodiscard]] int count(EventKind kind) const
    {
        return static_cast<int>(
            std::ranges::count_if(events.view(), [kind](const SimEvent& e) { return e.kind == kind; }));
    }

    [[nodiscard]] SimEvent first(EventKind kind) const
    {
        const auto at = std::ranges::find_if(events.view(), [kind](const SimEvent& e) { return e.kind == kind; });
        REQUIRE(at != events.view().end());
        return *at;
    }
};

} // namespace

TEST_SUITE("sim/entity-phase") {
TEST_CASE("a rocket flies straight, ages one tick and touches nothing in open air")
{
    Rig rig;
    const EntityId id = rig.spawn(EntityKind::TestRocket, 0, {0.0f, 5.0f, 0.0f}, {0.0f, 0.0f, 60.0f});
    rig.step();
    const EntityState* e = rig.find(id);
    REQUIRE(e != nullptr);
    CHECK(nearlyEqual(e->position, Vec3{0.0f, 5.0f, 1.0f}, 1e-5f)); // 60 m/s is one metre per tick, with no gravity
    CHECK(e->velocity == Vec3{0.0f, 0.0f, 60.0f});
    CHECK(e->ticksLeft == 179);
    CHECK(rig.events.count == 0);
}

TEST_CASE("a rocket into the floor despawns with EntityDespawned, and its slot is canonical again")
{
    Rig rig;
    rig.w.tick = 7;
    const EntityId id = rig.spawn(EntityKind::TestRocket, 2, {1.0f, 1.0f, 1.0f}, {0.0f, -60.0f, 0.0f});
    rig.step(); // 1 m down, from y = 1.0 to 0.0: the sphere's centre meets the floor at y = 0.25
    CHECK(rig.find(id) == nullptr);
    CHECK(rig.w.entityCount == 0);
    CHECK(rig.events.count == 1);
    CHECK(rig.events.items[0] == SimEvent{7, EventKind::EntityDespawned, 2, kNoSeat, 0, id.value});
    CHECK(rig.w.entities[0].kind == EntityKind::None);
}

TEST_CASE("a surface the entity is leaving does not block it: only a hit with n . d < 0 counts")
{
    Rig rig;
    // Each starts with its centre 0.05 m inside the floor's skin (0.25 m radius, centre at y = 0.2) and moves up, away
    // from it: an overlap at fraction 0, but the surface faces along the motion, not against it.
    const EntityId rocket = rig.spawn(EntityKind::TestRocket, 0, {0.0f, 0.2f, 0.0f}, {0.0f, 60.0f, 0.0f});
    const EntityId bouncer = rig.spawn(EntityKind::TestBouncer, 1, {5.0f, 0.2f, 0.0f}, {0.0f, 60.0f, 0.0f});
    // And one that slides along the surface it overlaps, at n . d = 0.
    const EntityId sliding = rig.spawn(EntityKind::TestRocket, 2, {10.0f, 0.2f, 0.0f}, {60.0f, 0.0f, 0.0f});
    rig.step();
    REQUIRE(rig.find(rocket) != nullptr);
    REQUIRE(rig.find(bouncer) != nullptr);
    REQUIRE(rig.find(sliding) != nullptr);
    CHECK(nearlyEqual(rig.find(rocket)->position.y, 1.2f, 1e-4f));
    CHECK(nearlyEqual(rig.find(sliding)->position, Vec3{11.0f, 0.2f, 0.0f}, 1e-4f));
    CHECK(rig.find(bouncer)->bounces == 0);
    CHECK(rig.events.count == 0);
}

TEST_CASE("an arena cast that overflows its 48 hits is counted in diag.hitOverflow")
{
    // 60 thin plates one behind the other, 0.15 m apart, all within the 20 m a rocket moves in the tick.
    ArenaDef grate;
    grate.name = "entity-phase grate";
    for (int i = 0; i < 60; ++i) {
        grate.parts.emplace_back(BoxPart{{0.0f, 5.0f, 1.0f + 0.15f * static_cast<float>(i)}, {2.0f, 2.0f, 0.05f}});
    }
    Rig rig(grate);
    const EntityId id = rig.spawn(EntityKind::TestRocket, 0, {0.0f, 5.0f, -0.5f}, {0.0f, 0.0f, 1200.0f});
    rig.step();
    CHECK(rig.diag.hitOverflow == 12); // 60 plates, 48 kept
    CHECK(rig.find(id) == nullptr);    // the first plate it meets stops it all the same
}

TEST_CASE("a rocket that meets a kart reports EntityHitKart for the victim, then despawns")
{
    Rig rig;
    rig.w.tick = 3;
    rig.kart(5, {0.0f, 0.6f, 0.0f});
    rig.restKarts();
    const EntityId id = rig.spawn(EntityKind::TestRocket, 1, {-1.5f, 0.6f, 0.0f}, {60.0f, 0.0f, 0.0f});
    rig.step();
    CHECK(rig.find(id) == nullptr);
    CHECK(rig.events.count == 2);
    // seatA is the victim, whatever the owner: the wire carries only that and the entity's id.
    CHECK(rig.first(EventKind::EntityHitKart) == SimEvent{3, EventKind::EntityHitKart, 5, kNoSeat, 0, id.value});
    CHECK(rig.first(EventKind::EntityDespawned) == SimEvent{3, EventKind::EntityDespawned, 1, kNoSeat, 0, id.value});
}

TEST_CASE("a rocket is not harmless to its owner: its own kart can be hit")
{
    Rig rig;
    rig.kart(4, {0.0f, 0.6f, 0.0f});
    rig.restKarts();
    rig.spawn(EntityKind::TestRocket, 4, {-1.5f, 0.6f, 0.0f}, {60.0f, 0.0f, 0.0f});
    rig.step();
    CHECK(rig.count(EventKind::EntityHitKart) == 1);
    CHECK(int{rig.first(EventKind::EntityHitKart).seatA} == 4);
}

TEST_CASE("a rocket moving at 60 m/s through a parked kart is hit on the crossing tick, not before and not after")
{
    Rig rig;
    rig.kart(0, {0.0f, 0.6f, 0.0f});
    rig.restKarts();
    const EntityId id = rig.spawn(EntityKind::TestRocket, 1, {-4.2f, 0.6f, 0.0f}, {60.0f, 0.0f, 0.0f});
    int hitTick = -1;
    for (int tick = 0; tick < 8 && hitTick < 0; ++tick) {
        rig.events.clear();
        rig.step();
        if (rig.find(id) == nullptr) {
            hitTick = tick;
        }
        rig.w.tick++;
    }
    CHECK(hitTick == 3); // x = -4.2, -3.2, -2.2, -1.2: the contact at x = -0.70 is inside the fourth move
    CHECK(rig.count(EventKind::EntityHitKart) == 1);
}

TEST_CASE("a rocket that crosses two karts in one move reports the nearer one, not the lower seat or the farther")
{
    Rig rig;
    rig.w.tick = 5;
    rig.kart(6, {0.0f, 0.6f, 0.0f});
    rig.kart(2, {1.4f, 0.6f, 0.0f});
    rig.restKarts();
    // 240 m/s is 4 m a tick, from x = -2 to x = 2: the side of seat 6's capsule is met at x = -0.70 (0.325 of the move)
    // and seat 2's at x = 0.70 (0.675). The nearer kart is the one with the higher seat, so picking the lowest seat and
    // picking the farthest kart both name seat 2.
    const EntityId id = rig.spawn(EntityKind::TestRocket, 1, {-2.0f, 0.6f, 0.0f}, {240.0f, 0.0f, 0.0f});
    rig.step();
    CHECK(rig.find(id) == nullptr);
    CHECK(rig.count(EventKind::EntityHitKart) == 1);
    CHECK(rig.first(EventKind::EntityHitKart) == SimEvent{5, EventKind::EntityHitKart, 6, kNoSeat, 0, id.value});
}

TEST_CASE("in an arena-and-kart tie the kart wins, and an arena hit strictly before the kart wins over it")
{
    {
        // The rocket starts inside the kart's capsule and inside the floor, so both fractions are 0 exactly.
        Rig rig;
        rig.kart(0, {0.0f, 0.6f, 0.0f});
        rig.restKarts();
        const EntityId id = rig.spawn(EntityKind::TestRocket, 1, {0.0f, 0.2f, 0.0f}, {0.0f, -60.0f, 0.0f});
        rig.step();
        CHECK(rig.find(id) == nullptr);
        CHECK(rig.count(EventKind::EntityHitKart) == 1);
    }
    {
        // Both are met within the move, the floor first: the centre reaches y = 0.25 half way in (0.5 of the move), and
        // the capsule's side 0.70 m from its axis 0.64 in. The floor is earlier, so no kart is reported.
        Rig rig;
        rig.kart(0, {0.0f, 0.6f, 0.0f});
        rig.restKarts();
        const EntityId id = rig.spawn(EntityKind::TestRocket, 1, {-1.2f, 0.5f, 0.0f}, {60.0f, -30.0f, 0.0f});
        rig.step();
        CHECK(rig.find(id) == nullptr);
        CHECK(rig.count(EventKind::EntityHitKart) == 0);
        CHECK(rig.count(EventKind::EntityDespawned) == 1);
    }
}

TEST_CASE("a bouncer off the floor reflects its vertical velocity, counts the bounce and lives on")
{
    Rig rig;
    rig.w.tick = 9;
    const EntityId id = rig.spawn(EntityKind::TestBouncer, 3, {2.0f, 0.5f, 1.0f}, {3.0f, -20.0f, -1.0f});
    rig.step();
    const EntityState* e = rig.find(id);
    REQUIRE(e != nullptr);
    // Gravity first: half the handling's (gravityScale 0.5), over one tick. The reflection is of that velocity.
    const float vy = -20.0f - 0.5f * rig.h.gravity * kDt;
    CHECK(nearlyEqual(e->velocity, Vec3{3.0f, -vy, -1.0f}, 1e-4f));
    CHECK(e->bounces == 1);
    CHECK(e->ticksLeft == 599);
    // It moved to the contact (the centre 0.25 m up), then 1 mm along the normal; the sweep's own x and z are scaled by
    // the fraction to the contact, (0.5 - 0.25) / |vy dt|.
    const float fraction = 0.25f / (-vy * kDt);
    CHECK(nearlyEqual(e->position.y, 0.251f, 1e-4f));
    CHECK(nearlyEqual(e->position.x, 2.0f + 3.0f * kDt * fraction, 1e-4f));
    CHECK(nearlyEqual(e->position.z, 1.0f - 1.0f * kDt * fraction, 1e-4f));
    CHECK(rig.events.count == 0);
}

TEST_CASE("a bouncer counts every bounce, and the count stops at 255")
{
    Rig rig;
    const EntityId id = rig.spawn(EntityKind::TestBouncer, 3, {2.0f, 0.5f, 1.0f}, {0.0f, -20.0f, 0.0f});
    findEntity(rig.w, id)->bounces = 254;
    rig.step();
    CHECK(rig.find(id)->bounces == 255);
    findEntity(rig.w, id)->position = {2.0f, 0.5f, 1.0f};
    findEntity(rig.w, id)->velocity = {0.0f, -20.0f, 0.0f};
    rig.step();
    CHECK(rig.find(id)->bounces == 255);
}

TEST_CASE("a bouncer that meets a kart reports EntityHitKart and keeps flying, without despawning")
{
    Rig rig;
    rig.w.tick = 4;
    rig.kart(2, {0.0f, 0.6f, 0.0f});
    rig.restKarts();
    const EntityId id = rig.spawn(EntityKind::TestBouncer, 6, {-1.5f, 0.6f, 0.0f}, {60.0f, 0.0f, 0.0f});
    rig.step();
    const EntityState* e = rig.find(id);
    REQUIRE(e != nullptr);
    CHECK(rig.events.count == 1);
    CHECK(rig.events.items[0] == SimEvent{4, EventKind::EntityHitKart, 2, kNoSeat, 0, id.value});
    CHECK(e->bounces == 0);
    CHECK(nearlyEqual(e->position.x, -0.5f, 1e-4f)); // it went on through, the whole move
    CHECK(e->ticksLeft == 599);
}

TEST_CASE("a bouncer that falls through a thin plate in one tick bounces at the plate, the first blocking hit")
{
    // A floor with its top at y = 0 and a plate above it with its top at y = 2.05. At 300 m/s the bouncer moves 5 m in
    // the tick, from y = 4 to about y = -1, so the cast meets both: the plate at 0.34 of the move and the floor at
    // 0.75.
    ArenaDef arena = floorArena(50.0f);
    arena.parts.emplace_back(BoxPart{{0.0f, 2.0f, 0.0f}, {5.0f, 0.05f, 5.0f}});
    Rig rig(arena);
    const EntityId id = rig.spawn(EntityKind::TestBouncer, 3, {0.0f, 4.0f, 0.0f}, {0.0f, -300.0f, 0.0f});
    rig.step();
    const EntityState* e = rig.find(id);
    REQUIRE(e != nullptr);
    CHECK(e->bounces == 1);
    CHECK(nearlyEqual(e->position.y, 2.301f, 1e-3f)); // the plate's top, the sphere's radius and the 1 mm skin
    CHECK(e->velocity.y > 290.0f);                    // reflected
}

TEST_CASE("a bouncer that goes through a kart into the floor in one tick reports the hit and also bounces")
{
    Rig rig;
    rig.w.tick = 8;
    rig.kart(2, {0.0f, 0.6f, 0.0f});
    rig.restKarts();
    // The move is about (1, -1): the capsule's side is met at 0.31 of it, the floor, once the centre is down to
    // y = 0.25, at 0.75. The kart is earlier, so the bouncer reports it, and then the floor still turns it.
    const EntityId id = rig.spawn(EntityKind::TestBouncer, 6, {-1.0f, 1.0f, 0.0f}, {60.0f, -60.0f, 0.0f});
    rig.step();
    const EntityState* e = rig.find(id);
    REQUIRE(e != nullptr);
    CHECK(rig.events.count == 1);
    CHECK(rig.events.items[0] == SimEvent{8, EventKind::EntityHitKart, 2, kNoSeat, 0, id.value});
    CHECK(e->bounces == 1);
    CHECK(nearlyEqual(e->position.y, 0.251f, 1e-3f));
    CHECK(e->velocity.y > 0.0f);
}

TEST_CASE("a mine triggers on the tick a kart sweeps across it, and never for its owner")
{
    // A kart drives along +z at 25 m/s (0.4167 m per tick) at x = 0 towards a mine at (0, 0.4, 0). The kart's centre is
    // 0.2 m above the mine's, so the mine's contact distance, 0.40 + 0.45 = 0.85 m, leaves 0.826 m along the axis: the
    // mine is touched once the front of the capsule, 0.55 m ahead of the kart's centre, is within it.
    constexpr float kStartZ = -5.0f;
    constexpr float kStep = 25.0f * kDt;
    constexpr float kReach = 0.55f + 0.82614f; // capsule half length + sqrt(0.85^2 - 0.2^2)
    int expectedTick = 0;
    while (kStartZ + kStep * static_cast<float>(expectedTick + 1) + kReach < 0.0f) {
        ++expectedTick;
    }
    REQUIRE(expectedTick == 8); // the ninth move ends at z = -1.25, with the front 0.126 m past the contact

    for (const uint8_t owner : {uint8_t{3}, uint8_t{0}}) {
        INFO("mine owner " << int{owner});
        Rig rig;
        rig.kart(0, {0.0f, 0.6f, kStartZ}, 0.0f, 25.0f);
        const EntityId id = rig.spawn(EntityKind::TestMine, owner, {0.0f, 0.4f, 0.0f});
        int triggeredAt = -1;
        for (int tick = 0; tick < 20 && triggeredAt < 0; ++tick) {
            rig.events.clear();
            rig.moveKart(0, {0.0f, 0.0f, kStep});
            rig.step();
            if (rig.find(id) == nullptr) {
                triggeredAt = tick;
            }
            rig.w.tick++;
        }
        if (owner == 3) {
            CHECK(triggeredAt == expectedTick);
            CHECK(rig.count(EventKind::EntityHitKart) == 1);
            CHECK(rig.count(EventKind::EntityDespawned) == 1);
            CHECK(rig.first(EventKind::EntityHitKart) ==
                  SimEvent{static_cast<Tick>(expectedTick), EventKind::EntityHitKart, 0, kNoSeat, 0, id.value});
            CHECK(rig.first(EventKind::EntityDespawned) ==
                  SimEvent{static_cast<Tick>(expectedTick), EventKind::EntityDespawned, 3, kNoSeat, 0, id.value});
        } else {
            // The owner's own kart drove through it, and the mine is still there with no hit.
            CHECK(triggeredAt == -1);
            CHECK(rig.find(id) != nullptr);
            CHECK(rig.count(EventKind::EntityHitKart) == 0);
        }
    }
}

TEST_CASE("a mine ignores its owner's kart, and with two strangers touching it at once picks the lower seat")
{
    Rig rig;
    rig.kart(1, {0.0f, 0.6f, 0.0f}); // the owner's, on top of the mine
    rig.kart(6, {0.0f, 0.6f, 0.6f}); // a stranger's, also touching it
    rig.kart(2, {0.0f, 0.6f, 0.5f}); // another stranger's
    rig.restKarts();
    const EntityId id = rig.spawn(EntityKind::TestMine, 1, {0.0f, 0.4f, 0.0f});
    rig.step();
    CHECK(rig.find(id) == nullptr);
    CHECK(rig.count(EventKind::EntityHitKart) == 1);
    CHECK(int{rig.first(EventKind::EntityHitKart).seatA} == 2); // both start inside, so fraction 0 each: the lower seat
}

TEST_CASE("a mine stays put and does not touch the arena, however it is spawned")
{
    Rig rig;
    const EntityId id = rig.spawn(EntityKind::TestMine, 0, {5.0f, 0.4f, 5.0f});
    for (int i = 0; i < 30; ++i) {
        rig.step();
        rig.w.tick++;
    }
    const EntityState* e = rig.find(id);
    REQUIRE(e != nullptr);
    CHECK(e->position == Vec3{5.0f, 0.4f, 5.0f});
    CHECK(e->ticksLeft == 1800 - 30);
    CHECK(rig.events.count == 0);
}

TEST_CASE("a turret is inert: a kart drives through it and nothing happens, until it expires")
{
    Rig rig;
    rig.kart(0, {0.0f, 0.6f, 0.0f});
    rig.restKarts();
    const EntityId id = rig.spawn(EntityKind::TestTurret, 3, {0.0f, 0.5f, 0.0f}); // inside the kart
    const EntityState before = *rig.find(id);
    rig.step();
    REQUIRE(rig.find(id) != nullptr);
    CHECK(rig.events.count == 0);
    EntityState after = *rig.find(id);
    CHECK(after.ticksLeft == before.ticksLeft - 1);
    after.ticksLeft = before.ticksLeft;
    CHECK(after.position == before.position);
    CHECK(after.velocity == before.velocity);
    CHECK(after.bounces == 0);
}

TEST_CASE("every kind lives exactly its lifetime and is despawned on the last tick")
{
    struct Life {
        EntityKind kind;
        int ticks;
    };
    for (const Life life :
         {Life{EntityKind::TestRocket, 180}, Life{EntityKind::TestMine, 1800}, Life{EntityKind::TestTurret, 600}}) {
        INFO("kind " << static_cast<int>(life.kind));
        Rig rig;
        rig.w.tick = 100;
        const EntityId id = rig.spawn(life.kind, 2, {0.0f, 8.0f, 0.0f});
        for (int call = 1; call <= life.ticks; ++call) {
            rig.events.clear();
            rig.step();
            if (call < life.ticks) {
                REQUIRE(rig.find(id) != nullptr);
                REQUIRE(rig.events.count == 0);
            }
            rig.w.tick++;
        }
        // The last call is the one at tick 100 + lifetime - 1, and the only one with an event.
        CHECK(rig.find(id) == nullptr);
        REQUIRE(rig.events.count == 1);
        CHECK(rig.events.items[0] ==
              SimEvent{static_cast<Tick>(100 + life.ticks - 1), EventKind::EntityDespawned, 2, kNoSeat, 0, id.value});
    }
}

TEST_CASE("an entity with no lifetime left, as a corrupt state could hold, despawns at once and never wraps")
{
    Rig rig;
    const EntityId id = rig.spawn(EntityKind::TestTurret, 4, {0.0f, 3.0f, 0.0f});
    findEntity(rig.w, id)->ticksLeft = 0;
    rig.step();
    CHECK(rig.find(id) == nullptr);
    REQUIRE(rig.events.count == 1);
    CHECK(rig.events.items[0].kind == EventKind::EntityDespawned);
}

TEST_CASE("a bouncer launched past the floor's edge despawns on the tick it passes y = -100 m")
{
    Rig rig(10.0f); // the floor reaches x = 10
    const EntityId id = rig.spawn(EntityKind::TestBouncer, 0, {8.0f, 1.0f, 0.0f}, {6.0f, 0.0f, 0.0f});
    int ticksAlive = 0;
    bool gone = false;
    for (int tick = 0; tick < 590 && !gone; ++tick) {
        rig.events.clear();
        const EntityState before = *rig.find(id);
        CHECK(before.position.y >= -100.0f); // never alive below the line
        rig.step();
        const EntityState* after = rig.find(id);
        if (after == nullptr) {
            gone = true;
            // What the move would have been: gravity first, then the velocity over one tick.
            const float vy = before.velocity.y - 0.5f * rig.h.gravity * kDt;
            CHECK(before.position.y + vy * kDt < -100.0f); // it did pass the line on this very tick
            CHECK(before.ticksLeft > 1);                   // and was not simply out of time
            REQUIRE(rig.events.count == 1);
            CHECK(rig.events.items[0] ==
                  SimEvent{static_cast<Tick>(tick), EventKind::EntityDespawned, 0, kNoSeat, 0, id.value});
        } else {
            ++ticksAlive;
        }
        rig.w.tick++;
    }
    CHECK(gone);
    CHECK(ticksAlive > 250); // about 4.85 s of fall: far from the floor's edge by then
    CHECK(ticksAlive < 330);
}

TEST_CASE("the kill height is strict: an entity at y = -100 stays, one below it goes")
{
    Rig rig;
    const EntityId stays = rig.spawn(EntityKind::TestTurret, 0, {0.0f, -100.0f, 0.0f});
    const EntityId goes = rig.spawn(EntityKind::TestTurret, 1, {0.0f, -100.01f, 0.0f});
    rig.step();
    CHECK(rig.find(stays) != nullptr);
    CHECK(rig.find(goes) == nullptr);
    CHECK(rig.count(EventKind::EntityDespawned) == 1);
}

TEST_CASE("gravity is by kind: a bouncer falls at half gravity, a rocket by projectileGravity, the rest not at all")
{
    Rig rig;
    rig.h.gravity = 20.0f;
    rig.h.projectileGravity = 6.0f;
    const EntityId rocket = rig.spawn(EntityKind::TestRocket, 0, {0.0f, 20.0f, 0.0f});
    const EntityId bouncer = rig.spawn(EntityKind::TestBouncer, 1, {10.0f, 20.0f, 0.0f});
    const EntityId mine = rig.spawn(EntityKind::TestMine, 2, {20.0f, 20.0f, 0.0f});
    const EntityId turret = rig.spawn(EntityKind::TestTurret, 3, {30.0f, 20.0f, 0.0f});
    rig.step();
    CHECK(nearlyEqual(rig.find(rocket)->velocity.y, -6.0f * kDt, 1e-6f));
    CHECK(nearlyEqual(rig.find(bouncer)->velocity.y, -10.0f * kDt, 1e-6f)); // 0.5 x 20, not projectileGravity
    CHECK(rig.find(mine)->velocity.y == 0.0f);
    CHECK(rig.find(turret)->velocity.y == 0.0f);
}

TEST_CASE("several entities removed in one call: none is skipped and the array stays canonical")
{
    Rig rig;
    // Six entities by owner, so by id: four rockets that hit the floor this tick, with two turrets between them. A
    // phase that steps on after a removal would leave the rocket that moved into the freed index.
    const std::array<EntityKind, 6> kinds = {EntityKind::TestRocket, EntityKind::TestRocket, EntityKind::TestTurret,
                                             EntityKind::TestRocket, EntityKind::TestRocket, EntityKind::TestTurret};
    std::array<EntityId, 6> ids{};
    for (std::size_t i = 0; i < kinds.size(); ++i) {
        const bool rocket = kinds[i] == EntityKind::TestRocket;
        ids[i] = rig.spawn(kinds[i], static_cast<uint8_t>(i), {static_cast<float>(i) * 3.0f, 0.5f, 0.0f},
                           rocket ? Vec3{0.0f, -60.0f, 0.0f} : Vec3{});
    }
    rig.step();
    CHECK(rig.w.entityCount == 2);
    CHECK(rig.count(EventKind::EntityDespawned) == 4);
    CHECK(rig.find(ids[2]) != nullptr);
    CHECK(rig.find(ids[5]) != nullptr);
    CHECK(rig.w.entities[0].id == ids[2].value);
    CHECK(rig.w.entities[1].id == ids[5].value);
    for (std::size_t i = 2; i < kMaxEntities; ++i) {
        CHECK(rig.w.entities[i].kind == EntityKind::None);
    }
}

TEST_CASE("the full array of 64 entities steps in one call, and the survivors stay in id order")
{
    Rig rig;
    // Seat s owns 4 rockets, 3 mines and 1 turret: the cap, 8 each. The rockets fly into the floor.
    for (uint8_t seat = 0; seat < kMaxKarts; ++seat) {
        for (int i = 0; i < kMaxProjectilesPerOwner; ++i) {
            rig.w.tick = static_cast<Tick>(i);
            rig.spawn(EntityKind::TestRocket, seat, {static_cast<float>(seat) * 4.0f, 0.4f, static_cast<float>(i)},
                      {0.0f, -60.0f, 0.0f});
        }
        for (int i = 0; i < kMaxTrapsPerOwner; ++i) {
            rig.w.tick = static_cast<Tick>(i);
            rig.spawn(EntityKind::TestMine, seat,
                      {static_cast<float>(seat) * 4.0f, 0.4f, 20.0f + static_cast<float>(i)});
        }
        rig.w.tick = 0;
        rig.spawn(EntityKind::TestTurret, seat, {static_cast<float>(seat) * 4.0f, 0.5f, 40.0f});
    }
    REQUIRE(rig.w.entityCount == kMaxEntities);
    rig.w.tick = 10;
    rig.step();
    CHECK(rig.w.entityCount == 32); // the 32 rockets are gone
    CHECK(rig.count(EventKind::EntityDespawned) == 32);
    CHECK(std::ranges::is_sorted(std::span{rig.w.entities}.first(32), {}, [](const EntityState& e) { return e.id; }));
}

TEST_CASE("fireTestLaunchers: one press spawns one rocket, 1.5 m ahead, at 35 m/s plus the kart's velocity")
{
    Rig rig;
    rig.w.tick = 12;
    constexpr float kYaw = 0.8f; // forward is (sin 0.8, 0, cos 0.8)
    rig.kart(3, {10.0f, 0.6f, -4.0f}, kYaw, 12.0f);
    std::array<InputCmd, kMaxKarts> inputs{};
    inputs[3].buttons = kFirePressed | kFireHeld;
    fireTestLaunchers(rig.w, inputs, rig.events);

    REQUIRE(rig.w.entityCount == 1);
    const EntityState& e = rig.w.entities[0];
    CHECK(e.id == makeEntityId(3, 12, 0).value);
    CHECK(e.kind == EntityKind::TestRocket);
    CHECK(e.ownerSeat == 3);
    CHECK(e.spawnTick == 12);
    CHECK(e.ticksLeft == 180);
    const Vec3 forward{0.717356f, 0.0f, 0.696707f};
    const KartState& kart = rig.w.karts[3];
    CHECK(nearlyEqual(e.position, kart.position + forward * 1.5f, 1e-4f));
    CHECK(nearlyEqual(e.velocity, forward * 35.0f + kart.velocity, 1e-3f));
    CHECK(nearlyEqual(e.velocity, forward * 47.0f, 1e-3f)); // the kart's own speed is 12 m/s along the same axis
    REQUIRE(rig.events.count == 1);
    CHECK(rig.events.items[0] == SimEvent{12, EventKind::EntitySpawned, 3, kNoSeat, 0, e.id});
}

TEST_CASE("fireTestLaunchers: a held button, a release or any other bit without a press edge spawns nothing")
{
    Rig rig;
    rig.kart(0, {0.0f, 0.6f, 0.0f});
    std::array<InputCmd, kMaxKarts> inputs{};
    for (const uint8_t buttons :
         {uint8_t{0}, uint8_t{kFireHeld}, uint8_t{kFireReleased}, uint8_t{kFireHeld | kFireReleased}, uint8_t{0xF8}}) {
        inputs[0].buttons = buttons;
        inputs[0].charge = 200;
        fireTestLaunchers(rig.w, inputs, rig.events);
    }
    CHECK(rig.w.entityCount == 0);
    CHECK(rig.events.count == 0);
}

TEST_CASE("fireTestLaunchers: only a driving, active kart fires, and each presser fires from its own seat")
{
    Rig rig;
    rig.w.tick = 2;
    rig.kart(1, {0.0f, 0.6f, 0.0f});
    rig.kart(4, {10.0f, 0.6f, 0.0f});
    rig.kart(6, {20.0f, 0.6f, 0.0f});
    rig.w.karts[6].life = LifeState::Wrecked;
    // Seat 2 has no kart at all (an empty slot), and presses too.
    std::array<InputCmd, kMaxKarts> inputs{};
    for (InputCmd& cmd : inputs) {
        cmd.buttons = kFirePressed;
    }
    inputs[4].buttons = 0;
    fireTestLaunchers(rig.w, inputs, rig.events);

    REQUIRE(rig.w.entityCount == 1);
    CHECK(rig.w.entities[0].id == makeEntityId(1, 2, 0).value);
    CHECK(rig.events.count == 1);

    // All three karts press at once: in seat order, three rockets, sorted by id.
    rig.w.karts[6].life = LifeState::Driving;
    rig.events.clear();
    rig.w.tick = 3;
    inputs[4].buttons = kFirePressed;
    fireTestLaunchers(rig.w, inputs, rig.events);
    REQUIRE(rig.w.entityCount == 4);
    CHECK(rig.w.entities[0].id == makeEntityId(1, 2, 0).value);
    CHECK(rig.w.entities[1].id == makeEntityId(1, 3, 0).value);
    CHECK(rig.w.entities[2].id == makeEntityId(4, 3, 0).value);
    CHECK(rig.w.entities[3].id == makeEntityId(6, 3, 0).value);
}

TEST_CASE("fireTestLaunchers: five presses on five ticks leave 4 live rockets and one EntityEvicted")
{
    Rig rig;
    rig.kart(2, {0.0f, 0.6f, 0.0f});
    std::array<InputCmd, kMaxKarts> inputs{};
    inputs[2].buttons = kFirePressed;
    for (Tick tick = 0; tick < 5; ++tick) {
        rig.w.tick = tick;
        rig.events.clear();
        fireTestLaunchers(rig.w, inputs, rig.events);
        if (tick < 4) {
            CHECK(rig.count(EventKind::EntityEvicted) == 0);
            CHECK(rig.events.count == 1);
        }
    }
    CHECK(rig.w.entityCount == 4);
    CHECK(countOwned(rig.w, 2, EntityClass::Projectile) == 4);
    REQUIRE(rig.count(EventKind::EntityEvicted) == 1);
    CHECK(rig.first(EventKind::EntityEvicted) ==
          SimEvent{4, EventKind::EntityEvicted, 2, kNoSeat, 0, makeEntityId(2, 0, 0).value}); // the oldest, tick 0
    CHECK(rig.first(EventKind::EntitySpawned).entity == makeEntityId(2, 4, 0).value);
    CHECK(rig.find(makeEntityId(2, 0, 0)) == nullptr);
    CHECK(rig.find(makeEntityId(2, 1, 0)) != nullptr);
}

TEST_CASE("a fired rocket clears its own kart, and hits the kart down the line on the tick it crosses it")
{
    Rig rig;
    rig.w.tick = 20;
    rig.kart(0, {0.0f, 0.6f, 0.0f}, 0.0f, 20.0f);
    rig.kart(5, {0.0f, 0.6f, 12.0f});
    std::array<InputCmd, kMaxKarts> inputs{};
    inputs[0].buttons = kFirePressed;
    rig.restKarts();
    fireTestLaunchers(rig.w, inputs, rig.events);
    REQUIRE(rig.w.entityCount == 1);
    const EntityId id{rig.w.entities[0].id};
    rig.events.clear();

    // It starts 1.5 m ahead and moves 55 m/s, 0.9167 m a tick, while its owner drives on at 20 m/s along the same line.
    // Seat 5's capsule is touched at z = 12 - 0.55 - 0.70 = 10.75, inside the 11th move (the 10th ends at z = 10.667).
    int hitTick = -1;
    int victim = -1;
    for (int tick = 0; tick < 30 && hitTick < 0; ++tick) {
        rig.moveKart(0, {0.0f, 0.0f, 20.0f * kDt});
        rig.step();
        if (rig.count(EventKind::EntityHitKart) > 0) {
            hitTick = tick;
            victim = rig.first(EventKind::EntityHitKart).seatA;
        }
        rig.events.clear();
        rig.w.tick++;
    }
    CHECK(hitTick == 10);
    CHECK(victim == 5);
    CHECK(rig.find(id) == nullptr);
}

TEST_CASE("stepEntities touches nothing but the entities, and the events are the only other output")
{
    Rig rig;
    rig.kart(0, {0.0f, 0.6f, 0.0f}, 0.3f, 10.0f);
    rig.restKarts();
    rig.spawn(EntityKind::TestRocket, 1, {-1.5f, 0.6f, 0.0f}, {60.0f, 0.0f, 0.0f});
    rig.spawn(EntityKind::TestBouncer, 2, {3.0f, 4.0f, 3.0f}, {1.0f, 2.0f, 3.0f});
    const WorldState before = rig.w;
    rig.step();
    CHECK(rig.w.tick == before.tick); // the step, not the phase, advances the tick
    CHECK(rig.w.rngState == before.rngState);
    CHECK(rig.w.rngInc == before.rngInc);
    CHECK(std::ranges::equal(std::as_bytes(std::span{rig.w.karts}), std::as_bytes(std::span{before.karts})));
    CHECK(std::ranges::equal(std::as_bytes(std::span{rig.w.pairCooldown}),
                             std::as_bytes(std::span{before.pairCooldown})));
}
} // TEST_SUITE("sim/entity-phase")
