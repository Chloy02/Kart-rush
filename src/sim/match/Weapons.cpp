// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/match/Weapons.hpp"

#include "core/Quat.hpp"

#include <algorithm>
#include <array>
#include <cstddef>

namespace kr::sim {

namespace {

// M1's kTestRocketMuzzle (world/EntityPhase.cpp): just clear of the chassis capsule.
constexpr float kMuzzleAhead = 1.5f;

// Indexed by WeaponKind, spec §3's starting values. constexpr, so kr_sim keeps no static initialiser (M0 R14).
constexpr std::array<WeaponDef, kWeaponKinds> kWeaponDefs{{
    {}, // None: all zero
    {.ammo = kStingerRounds,
     .cooldownTicks = 3,
     .damage = 1,
     .range = 30.0f,
     .fullDamageRange = 10.0f,
     .coneCos = 0.81915204f, // cos 35°, a literal: no libm in src/sim
     .falloffEnd256 = 128},
    {.ammo = 3,
     .cooldownTicks = 15,
     .windupTicks = 6,
     .flightTicks = 180,
     .speed = 35.0f,
     .damage = 45,
     .splashDamage = 20,
     .splashRadius = 2.5f},
    {.ammo = 3, .cooldownTicks = 15, .damage = 100, .dropBehind = 1.6f},
    {.ammo = 1, .cooldownTicks = 360, .speedScale = 1.25f, .steerScale = 1.3f},
    {.ammo = 4,
     .cooldownTicks = 30,
     .windupTicks = 6,
     .flightTicks = 240,
     .damage = 100,
     .splashDamage = 45,
     .splashRadius = 4.0f,
     .range = 30.0f,
     .minRange = 8.0f,
     .fullChargeTicks = 60},
    {.ammo = 3,
     .cooldownTicks = 15,
     .windupTicks = 6,
     .flightTicks = 120,
     .speed = 45.0f,
     .damage = 10,
     .freezeTicks = 150},
    {.ammo = 1, .cooldownTicks = 300, .speedScale = 1.45f, .steerScale = 1.0f},
    {.ammo = 1, .cooldownTicks = 15, .flightTicks = 600, .damage = 2, .range = 25.0f, .roundTicks = 10},
}};
static_assert(static_cast<std::size_t>(WeaponKind::Sentry) + 1 == kWeaponDefs.size());

} // namespace

const WeaponDef& weaponDef(WeaponKind k)
{
    const auto index = static_cast<std::size_t>(k);
    return index < kWeaponDefs.size() ? kWeaponDefs[index] : kWeaponDefs[0];
}

float boomerRange(uint8_t charge)
{
    const WeaponDef& def = weaponDef(WeaponKind::Boomer);
    const auto held = static_cast<float>(std::min(charge, def.fullChargeTicks));
    return def.minRange + (def.range - def.minRange) * held / static_cast<float>(def.fullChargeTicks);
}

core::Vec3 muzzle(const KartState& k)
{
    return k.position + core::rotate(k.orientation, core::Vec3{0.0f, 0.0f, 1.0f}) * kMuzzleAhead;
}

} // namespace kr::sim
