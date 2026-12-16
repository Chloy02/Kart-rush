// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Entities: everything in the world that is neither a kart nor the arena (projectiles, traps, deployables). Their kinds
// are data (kindDef); their state is plain data inside WorldState. M1 has test kinds only; M3 adds the weapons.
#pragma once

#include "core/Vec3.hpp"
#include "sim/SimTypes.hpp"

#include <compare>
#include <cstdint>
#include <type_traits>

namespace kr::sim {

enum class EntityKind : uint8_t {
    None = 0,
    TestRocket = 1,
    TestBouncer = 2,
    TestMine = 3,
    TestTurret = 4,
    Rocket = 5,    // M3: a Tri-Rocket, from its press tick (D6)
    Mine = 6,      // M3: a Pocket Mine
    Shell = 7,     // M6: a Boomer's shell, from its release tick, arming on the muzzle
    FrostShot = 8, // M6: a Frost Blaster's shot, arming on the muzzle
    Sentry = 9     // M6: a Sentry turret (D15)
};
enum class EntityClass : uint8_t { Projectile, Trap, Deployable };

struct EntityKindDef {
    EntityClass cls;
    float radius;       // m
    float gravityScale; // times the handling's gravity
    uint16_t lifetimeTicks;
    bool bouncesOffArena; // otherwise an arena hit despawns it
    bool harmlessToOwner;
    friend bool operator==(const EntityKindDef&, const EntityKindDef&) = default;
};

// The definition of kind k:
//   TestRocket  {Projectile, 0.25, 0,   180,  false, false}   TestBouncer {Projectile, 0.25, 0.5, 600, true,  false}
//   TestMine    {Trap,       0.40, 0,   1800, false, true }   TestTurret  {Deployable, 0.50, 0,   600, false, true }
//   Rocket      {Projectile, 0.25, 0,   186,  false, true }   Mine        {Trap,       0.40, 1.0, 1800, false, true}
//   Shell       {Projectile, 0.30, 1.0, 246,  false, true }   FrostShot   {Projectile, 0.25, 0,   126,  false, true}
//   Sentry      {Deployable, 0.50, 1.0, 600,  false, true }   (M6)
// (the Rocket's 186: 6 arming + 180 flying; the Shell's 246: 6 + 240; the FrostShot's 126: 6 + 120).
// Total: None, and any value no kind has (as a corrupt snapshot could carry), give the all-zero definition rather than
// read past the table.
[[nodiscard]] const EntityKindDef& kindDef(EntityKind k);

// An entity's stable id (ADR-004): the owner's seat, the low 16 bits of the spawn tick and the slot within that tick,
// as (owner << 24) | ((tick & 0xFFFF) << 8) | slot. Ids order by owner, then tick, then slot.
struct EntityId {
    uint32_t value = 0;
    friend auto operator<=>(const EntityId&, const EntityId&) = default;
};

[[nodiscard]] constexpr EntityId makeEntityId(uint8_t ownerSeat, Tick spawnTick, uint8_t slot)
{
    return EntityId{(uint32_t{ownerSeat} << 24) | ((spawnTick & 0xFFFFu) << 8) | uint32_t{slot}};
}

[[nodiscard]] constexpr uint8_t ownerOf(EntityId id)
{
    return static_cast<uint8_t>(id.value >> 24);
}

[[nodiscard]] constexpr uint8_t slotOf(EntityId id)
{
    return static_cast<uint8_t>(id.value & 0xFFu);
}

// One entity slot. All-zero bytes is an empty slot (kind None).
struct EntityState {
    core::Vec3 position;
    core::Vec3 velocity;
    uint32_t id = 0;                 // EntityId::value
    uint32_t spawnTick = 0;          // the full tick, for evicting the oldest
    uint16_t ticksLeft = 0, aux = 0; // aux: a per-kind payload, for M3
    EntityKind kind = EntityKind::None;
    uint8_t ownerSeat = 0, bounces = 0, flags = 0; // flags: kEntityArming | kEntityResting (M3)
};
static_assert(sizeof(EntityState) == 40 && std::is_trivially_copyable_v<EntityState>);

// EntityState::flags bits (M3). Arming: a Tri-Rocket in its wind-up, riding its owner's muzzle, with aux = ticks to
// launch (D6). Resting: a Pocket Mine at rest where it first touched the arena.
inline constexpr uint8_t kEntityArming = 1, kEntityResting = 2;

} // namespace kr::sim
