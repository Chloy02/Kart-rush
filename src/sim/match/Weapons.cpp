// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/match/Weapons.hpp"

#include "core/Quat.hpp"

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
}};
static_assert(static_cast<std::size_t>(WeaponKind::SpikeRing) + 1 == kWeaponDefs.size());

} // namespace

const WeaponDef& weaponDef(WeaponKind k)
{
    const auto index = static_cast<std::size_t>(k);
    return index < kWeaponDefs.size() ? kWeaponDefs[index] : kWeaponDefs[0];
}

core::Vec3 muzzle(const KartState& k)
{
    return k.position + core::rotate(k.orientation, core::Vec3{0.0f, 0.0f, 1.0f}) * kMuzzleAhead;
}

} // namespace kr::sim
