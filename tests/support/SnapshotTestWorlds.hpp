// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Worlds, inputs, events and random content for the snapshot codec's tests (Task 14): builders for the quantised worlds
// and the content the tests encode, the seeded generators that make random worlds and the worlds a server would have a
// few ticks later, and the comparison of what a decode must give back. Shared by SnapshotLayoutTest.cpp,
// SnapshotLimitTest.cpp and SnapshotDecoderTest.cpp; no TEST_CASE lives here, and every function is inline, so that
// each of those files can include it.
#pragma once

#include "core/Rng.hpp"
#include "net/model/InputPipeline.hpp"
#include "net/model/SnapshotCodec.hpp"
#include "sim/Events.hpp"
#include "sim/Quantization.hpp"
#include "sim/SimTypes.hpp"
#include "sim/world/EntityState.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <optional>
#include <vector>

namespace kr::test::snapshot {

using namespace kr::net;
using namespace kr::sim;
using kr::core::Rng;

inline constexpr size_t kLimitBits = kMaxPacketPayload * 8;
inline constexpr int32_t kPosLimit = 1 << 20; // s21: [-kPosLimit, kPosLimit - 1] codes, +-1024 m

// ---- building worlds ----

inline std::array<uint16_t*, 10> timersOf(QuantizedKart& k)
{
    return {&k.boostTicks, &k.stunTicks, &k.freezeTicks,  &k.invulnTicks, &k.respawnTicks,
            &k.airTicks,   &k.wallTicks, &k.landingTicks, &k.charge,      &k.weaponCooldown};
}

inline QuantizedWorld worldAt(Tick tick)
{
    QuantizedWorld w;
    w.tick = tick;
    w.rngState = 0x0123456789ABCDEFull;
    w.rngInc = 0xDA3E39CB94B95BDBull; // odd, like every real increment
    return w;
}

inline QuantizedEntity makeEntity(EntityKind kind, uint8_t owner, Tick spawn, uint8_t slot)
{
    QuantizedEntity e;
    e.kind = static_cast<uint8_t>(kind);
    e.ownerSeat = owner;
    e.spawnTick = spawn;
    e.id = makeEntityId(owner, spawn, slot).value;
    e.ticksLeft = kindDef(kind).lifetimeTicks;
    return e;
}

// Fills the entity table from a list in any order: sorted by id, the slots beyond the count all-zero.
inline void setEntities(QuantizedWorld& w, std::vector<QuantizedEntity> list)
{
    std::ranges::sort(list, {}, &QuantizedEntity::id);
    list.erase(std::unique(list.begin(), list.end(), [](auto& a, auto& b) { return a.id == b.id; }), list.end());
    REQUIRE(list.size() <= static_cast<size_t>(kMaxEntities));
    w.entities = {};
    std::ranges::copy(list, w.entities.begin());
    w.entityCount = static_cast<uint32_t>(list.size());
}

inline QuantizedKart kartAt(int32_t x, int32_t y, int32_t z)
{
    QuantizedKart k;
    k.active = 1;
    k.position = {x, y, z};
    k.orientation = 0x12345678;
    k.velocity = {1, 2, 3};
    k.angularVelocity = {4, 5, 6};
    k.suspension = {10, 20, 30, 40};
    k.boostTicks = 7;
    k.flags = 0x11;
    k.surface = 2;
    k.health = 100;
    k.weapon = 1;
    k.ammo = 3;
    k.lastAttacker = -1;
    return k;
}

// The kart changed in every group, with an absolute position (3 m on each axis) and 3 timers.
inline QuantizedKart changedKart(QuantizedKart k)
{
    for (int32_t& c : k.position) {
        c += 3000;
    }
    k.orientation ^= 0x55555555u;
    for (size_t i = 0; i < 3; ++i) {
        k.velocity[i] = static_cast<int16_t>(k.velocity[i] + 100);
        k.angularVelocity[i] = static_cast<int16_t>(k.angularVelocity[i] - 100);
    }
    for (uint16_t& s : k.suspension) {
        s = static_cast<uint16_t>(s + 1);
    }
    k.flags ^= 0x0F;
    k.life ^= 1;
    k.surface = static_cast<uint8_t>(k.surface + 1);
    k.boostTicks = static_cast<uint16_t>(k.boostTicks + 5);
    k.stunTicks = 9;
    k.charge = 33;
    k.health = static_cast<uint8_t>(k.health - 10);
    k.weapon = 2;
    k.ammo = 1;
    return k;
}

// A moving projectile with a velocity, aux 0.
inline QuantizedEntity mover(EntityKind kind, uint8_t owner, Tick spawn, uint8_t slot, int32_t x)
{
    QuantizedEntity e = makeEntity(kind, owner, spawn, slot);
    e.position = {x, 500, -x};
    e.velocity = {2000, -300, 4000};
    return e;
}

// What an entity left alone is predicted to be `elapsed` ticks later: only ticksLeft moves.
inline QuantizedEntity later(QuantizedEntity e, uint32_t elapsed)
{
    e.ticksLeft = elapsed >= e.ticksLeft ? uint16_t{0} : static_cast<uint16_t>(e.ticksLeft - elapsed);
    return e;
}

// Moves every axis by 3 m: more than the 2 m a posD delta holds, so the position goes out absolute.
inline QuantizedEntity moved(QuantizedEntity e)
{
    for (int32_t& c : e.position) {
        c += 3000;
    }
    return e;
}

// ---- events and inputs ----

inline SimEvent entityEvent(EventKind kind, Tick tick, uint32_t id, uint8_t victim = 0)
{
    SimEvent e;
    e.tick = tick;
    e.kind = kind;
    e.entity = id;
    e.seatA = kind == EventKind::EntityHitKart ? victim : ownerOf(EntityId{id});
    return e;
}

inline SimEvent bumpEvent(Tick tick, uint8_t a, uint8_t b)
{
    SimEvent e;
    e.tick = tick;
    e.kind = EventKind::KartBump;
    e.seatA = a;
    e.seatB = b;
    return e;
}

inline InputCmd cmd(int steer, int throttle, uint8_t buttons = 0, uint8_t charge = 0)
{
    return InputCmd{static_cast<int8_t>(steer), static_cast<int8_t>(throttle), buttons, charge};
}

// n commands from `first`, each different from the one before: the steer changes every tick and the fire button is
// released on the even ones and pressed on the odd ones, which is the dearest a run gets (27 and 19 bits, and a flag).
inline InputRun churn(Tick first, int n, int seed = 0)
{
    InputRun run;
    run.firstTick = first;
    for (int i = 0; i < n; ++i) {
        run.cmds[static_cast<size_t>(i)] =
            i % 2 == 0 ? cmd(i * 7 - 40 + seed, 100, kFireReleased, static_cast<uint8_t>(20 + i))
                       : cmd(i * 7 - 40 + seed, 100, kFireHeld | kFirePressed);
    }
    run.count = n;
    return run;
}

// Every seat occupied, each with the dearest applied command (a release) and `held[seat]` held ones.
inline void fillInputs(SnapshotContent& c, const std::array<int, kMaxKarts>& held)
{
    c.inputs.occupiedSeats = 0xFF;
    for (size_t seat = 0; seat < kMaxKarts; ++seat) {
        c.inputs.appliedAtTick[seat] = {cmd(static_cast<int>(seat) * 10, 90, kFireReleased, 17), false};
        c.inputs.held[seat] = churn(c.header.tick + 1, held[seat], static_cast<int>(seat));
        c.inputs.held[seat].count = held[seat];
    }
}

inline SnapshotContent contentOf(const QuantizedWorld& w)
{
    SnapshotContent c;
    c.header.tick = w.tick;
    c.header.inputLead = 2;
    c.header.ackedInputTick = w.tick + 2;
    c.header.echoTimeMs = 4321;
    c.state = w;
    return c;
}

inline void setEvents(SnapshotContent& c, const std::vector<SimEvent>& events)
{
    REQUIRE(events.size() <= static_cast<size_t>(kMaxEventsPerSnapshot));
    c.events = {};
    std::ranges::copy(events, c.events.begin());
    c.eventCount = static_cast<int>(events.size());
}

// ---- random content ----

class Gen {
  public:
    explicit Gen(uint64_t seed) : rng_(seed, 0x14) {}
    uint32_t below(uint32_t n) { return rng_.nextBelow(n); }
    bool chance(uint32_t percent) { return below(100) < percent; }
    int32_t range(int32_t lo, int32_t hi) { return rng_.nextRange(lo, hi); }
    uint32_t u32() { return rng_.nextU32(); }
    uint64_t u64() { return (uint64_t{u32()} << 32) | u32(); }

  private:
    Rng rng_;
};

inline int32_t clampPos(int64_t v)
{
    return static_cast<int32_t>(std::clamp<int64_t>(v, -kPosLimit, kPosLimit - 1));
}

inline QuantizedKart randomKart(Gen& g, Tick now)
{
    QuantizedKart k;
    k.active = 1;
    for (int32_t& c : k.position) {
        c = g.range(-kPosLimit, kPosLimit - 1);
    }
    k.orientation = g.u32();
    for (size_t i = 0; i < 3; ++i) {
        k.velocity[i] = static_cast<int16_t>(g.range(-32768, 32767));
        k.angularVelocity[i] = static_cast<int16_t>(g.range(-32768, 32767));
    }
    for (uint16_t& s : k.suspension) {
        s = static_cast<uint16_t>(g.below(4096));
    }
    for (uint16_t* t : timersOf(k)) {
        *t = g.chance(30) ? uint16_t{0} : static_cast<uint16_t>(g.u32());
    }
    k.flags = static_cast<uint8_t>(g.u32());
    k.life = static_cast<uint8_t>(g.below(2));
    k.surface = static_cast<uint8_t>(g.u32());
    k.health = static_cast<uint8_t>(g.u32());
    k.weapon = static_cast<uint8_t>(g.u32());
    k.ammo = static_cast<uint8_t>(g.u32());
    if (g.chance(60)) {
        k.lastAttacker = static_cast<int8_t>(g.below(8));
        k.lastAttackTick = now - g.below(std::min<Tick>(now, 60000) + 1); // room to age 126 ticks more
    } else {
        k.lastAttacker = -1;
    }
    return k;
}

inline QuantizedKart mutateKart(Gen& g, QuantizedKart k, Tick now)
{
    const QuantizedKart f = randomKart(g, now);
    if (g.chance(50)) {
        for (size_t i = 0; i < 3; ++i) {
            k.position[i] = g.chance(50) ? clampPos(int64_t{k.position[i]} + g.range(-3000, 3000)) : f.position[i];
        }
    }
    if (g.chance(50)) {
        k.orientation = f.orientation;
    }
    if (g.chance(50)) {
        k.velocity = f.velocity;
    }
    if (g.chance(50)) {
        k.angularVelocity = f.angularVelocity;
    }
    if (g.chance(50)) {
        k.suspension = f.suspension;
    }
    if (g.chance(50)) {
        k.flags = f.flags, k.life = f.life, k.surface = f.surface;
    }
    if (g.chance(50)) {
        QuantizedKart fresh = f;
        auto from = timersOf(fresh), to = timersOf(k);
        for (size_t i = 0; i < to.size(); ++i) {
            *to[i] = g.chance(40) ? *from[i] : *to[i];
        }
    }
    if (g.chance(50)) {
        k.health = f.health, k.weapon = f.weapon, k.ammo = f.ammo;
        k.lastAttacker = f.lastAttacker, k.lastAttackTick = f.lastAttackTick;
    }
    return k;
}

inline QuantizedEntity randomEntity(Gen& g, Tick spawn)
{
    QuantizedEntity e = makeEntity(static_cast<EntityKind>(1 + g.below(4)), static_cast<uint8_t>(g.below(8)), spawn,
                                   static_cast<uint8_t>(g.below(4)));
    for (int32_t& c : e.position) {
        c = g.range(-kPosLimit, kPosLimit - 1);
    }
    if (g.chance(60)) {
        for (int16_t& v : e.velocity) {
            v = static_cast<int16_t>(g.range(-32768, 32767));
        }
    }
    e.ticksLeft = static_cast<uint16_t>(g.u32());
    e.aux = g.chance(50) ? uint16_t{0} : static_cast<uint16_t>(g.u32());
    e.bounces = static_cast<uint8_t>(g.u32());
    e.flags = static_cast<uint8_t>(g.u32());
    return e;
}

inline void mutateEntity(Gen& g, QuantizedEntity& e)
{
    const QuantizedEntity f = randomEntity(g, e.spawnTick);
    if (g.chance(50)) {
        for (int32_t& c : e.position) {
            c = clampPos(int64_t{c} + g.range(-3000, 3000));
        }
    }
    if (g.chance(50)) {
        e.velocity = g.chance(30) ? std::array<int16_t, 3>{} : f.velocity;
    }
    if (g.chance(50)) {
        e.ticksLeft = f.ticksLeft;
    }
    if (g.chance(50)) {
        e.aux = f.aux, e.bounces = f.bounces, e.flags = f.flags;
    }
}

inline QuantizedWorld randomWorld(Gen& g, Tick tick, uint32_t maxEntities = kMaxEntities)
{
    QuantizedWorld w = worldAt(tick);
    w.rngState = g.u64();
    w.rngInc = g.u64() | 1u;
    for (uint8_t& c : w.pairCooldown) {
        c = static_cast<uint8_t>(g.below(16));
    }
    for (QuantizedKart& k : w.karts) {
        k = g.chance(70) ? randomKart(g, tick) : QuantizedKart{};
    }
    std::vector<QuantizedEntity> list;
    for (uint32_t n = g.below(maxEntities + 1); n > 0; --n) {
        list.push_back(randomEntity(g, tick - g.below(std::min<Tick>(tick, 60000) + 1)));
    }
    setEntities(w, list);
    return w;
}

// The world `tick - base.tick` ticks on, as a server would have it: karts join, leave and change a few groups, entities
// are removed, left alone (so only ticksLeft moves), changed or added, and one now and then keeps its id under another
// kind, which the delta sends as a removal and an addition.
inline QuantizedWorld evolveWorld(Gen& g, const QuantizedWorld& base, Tick tick)
{
    QuantizedWorld w = base;
    w.tick = tick;
    const uint32_t elapsed = tick - base.tick;
    if (g.chance(50)) {
        w.rngState = g.u64();
        w.rngInc = g.chance(30) ? (g.u64() | 1u) : w.rngInc;
    }
    if (g.chance(50)) {
        for (uint8_t& c : w.pairCooldown) {
            c = static_cast<uint8_t>(g.below(16));
        }
    }
    for (size_t i = 0; i < kMaxKarts; ++i) {
        const uint32_t roll = g.below(5);
        if (roll == 0) {
            w.karts[i] = QuantizedKart{};
        } else if (roll == 1) {
            w.karts[i] = randomKart(g, tick);
        } else if (roll == 2 && base.karts[i].active != 0) {
            w.karts[i] = mutateKart(g, base.karts[i], tick);
        }
    }
    std::vector<QuantizedEntity> list;
    for (uint32_t i = 0; i < base.entityCount; ++i) {
        const uint32_t roll = g.below(100);
        if (roll < 15) {
            continue;
        }
        QuantizedEntity e = later(base.entities[i], elapsed);
        if (roll < 45) {
            mutateEntity(g, e);
        } else if (roll < 48) {
            e.kind = static_cast<uint8_t>(e.kind % 4 + 1);
        }
        list.push_back(e);
    }
    for (uint32_t n = g.below(6); n > 0 && list.size() < static_cast<size_t>(kMaxEntities); --n) {
        list.push_back(randomEntity(g, base.tick + 1 + g.below(elapsed)));
    }
    setEntities(w, list);
    return w;
}

inline InputCmd randomCmd(Gen& g)
{
    const auto buttons = static_cast<uint8_t>(g.below(8));
    return cmd(g.range(-127, 127), g.range(-127, 127), buttons,
               (buttons & kFireReleased) != 0 ? static_cast<uint8_t>(g.u32()) : uint8_t{0});
}

inline SimEvent randomEvent(Gen& g, Tick now)
{
    const Tick tick = now - g.below(std::min<Tick>(now, 1023) + 1);
    const uint32_t id =
        makeEntityId(static_cast<uint8_t>(g.below(8)), g.below(65536), static_cast<uint8_t>(g.u32())).value;
    switch (g.below(5)) {
    case 0:
        return bumpEvent(tick, static_cast<uint8_t>(g.below(8)), static_cast<uint8_t>(g.below(8)));
    case 1:
        return entityEvent(EventKind::EntitySpawned, tick, id);
    case 2:
        return entityEvent(EventKind::EntityDespawned, tick, id);
    case 3:
        return entityEvent(EventKind::EntityEvicted, tick, id);
    default:
        return entityEvent(EventKind::EntityHitKart, tick, id, static_cast<uint8_t>(g.below(8)));
    }
}

inline SnapshotContent randomContent(Gen& g, const QuantizedWorld& w)
{
    SnapshotContent c = contentOf(w);
    c.header.inputLead = static_cast<int8_t>(g.range(-128, 127));
    c.header.ackedInputTick =
        g.chance(80) ? std::optional<Tick>(static_cast<Tick>(int64_t{w.tick} + g.range(-127, 127))) : std::nullopt;
    c.header.echoTimeMs = static_cast<uint16_t>(g.u32());
    c.inputs.occupiedSeats = static_cast<uint8_t>(g.u32());
    for (size_t seat = 0; seat < kMaxKarts; ++seat) {
        if ((c.inputs.occupiedSeats & (1u << seat)) == 0) {
            continue;
        }
        c.inputs.appliedAtTick[seat] = {randomCmd(g), g.chance(30)};
        InputRun& run = c.inputs.held[seat];
        run.count = static_cast<int>(g.below(13));
        run.firstTick = w.tick + 1 + g.below(64);
        for (int i = 0; i < run.count; ++i) {
            run.cmds[static_cast<size_t>(i)] =
                i > 0 && g.chance(40) ? run.cmds[static_cast<size_t>(i - 1)] : randomCmd(g);
        }
    }
    std::vector<SimEvent> events;
    for (uint32_t n = g.below(kMaxEventsPerSnapshot + 1); n > 0; --n) {
        events.push_back(randomEvent(g, w.tick));
    }
    setEvents(c, events);
    return c;
}

// ---- comparing ----

inline bool sameRun(const InputRun& a, const InputRun& b)
{
    return a.count == b.count && (a.count == 0 || a.firstTick == b.firstTick) &&
           std::equal(a.cmds.begin(), a.cmds.begin() + a.count, b.cmds.begin());
}

// Everything the wire carries; the baseline tick is the decoder's to set.
inline bool sameContent(const SnapshotContent& a, const SnapshotContent& b)
{
    if (a.header.tick != b.header.tick || a.header.inputLead != b.header.inputLead ||
        a.header.ackedInputTick != b.header.ackedInputTick || a.header.echoTimeMs != b.header.echoTimeMs ||
        !(a.state == b.state) || a.inputs.occupiedSeats != b.inputs.occupiedSeats || a.eventCount != b.eventCount) {
        return false;
    }
    for (size_t seat = 0; seat < kMaxKarts; ++seat) {
        if ((a.inputs.occupiedSeats & (1u << seat)) != 0 &&
            (!(a.inputs.appliedAtTick[seat].cmd == b.inputs.appliedAtTick[seat].cmd) ||
             a.inputs.appliedAtTick[seat].repeated != b.inputs.appliedAtTick[seat].repeated ||
             !sameRun(a.inputs.held[seat], b.inputs.held[seat]))) {
            return false;
        }
    }
    return std::equal(a.events.begin(), a.events.begin() + a.eventCount, b.events.begin());
}

} // namespace kr::test::snapshot
