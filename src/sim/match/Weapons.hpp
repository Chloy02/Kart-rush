// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The weapons as data (spec §3; M3 plan, Contracts): what a box gives and what each weapon does, and the questions
// about a kart's weapon that the step and presentation both ask. Presentation may include it (P1 bans only
// MatchPhases.hpp). A kart's weapon lives in three KartState fields, with no field of its own (D5): `weapon` (a
// WeaponKind), `ammo` and `weaponCooldown`. A weapon with ammo 0 is spent, and is cleared once its cooldown is 0.
#pragma once

#include "core/Vec3.hpp"
#include "sim/kart/KartState.hpp"

#include <cstdint>

namespace kr::sim {

enum class WeaponKind : uint8_t { None = 0, Stinger = 1, TriRockets = 2, PocketMines = 3, SpikeRing = 4 };
inline constexpr int kWeaponKinds = 5;

// The Stinger's magazine, what a box gives (weaponDef(Stinger).ammo): it is firing while 0 < ammo < 120.
inline constexpr uint8_t kStingerRounds = 120;

// Every field, concretely (review I1). Fields a weapon does not use are 0.
struct WeaponDef {
    uint8_t ammo = 0;                          // what a box gives: rounds, rockets, mines, or 1
    uint16_t cooldownTicks = 0;                // after each use: the Stinger's round interval; the Spike Ring's time
    uint16_t windupTicks = 0, flightTicks = 0; // Tri-Rockets: 6, 180
    float speed = 0;                           // Tri-Rockets: m/s along the forward, on top of the kart's velocity
    uint8_t damage = 0, splashDamage = 0;      // Tri-Rockets 45, 20; Pocket Mines 100, 0; Stinger 1 (a full round)
    float splashRadius = 0;                    // Tri-Rockets: m, to the chassis surface
    float range = 0, fullDamageRange = 0;      // Stinger: 30, 10 m
    float coneCos = 0;                         // Stinger: 0.81915204f, cos 35° as a literal (no libm)
    uint16_t falloffEnd256 = 0;                // Stinger: the damage at range, in 1/256: 128 (0.5)
    float dropBehind = 0;                      // Pocket Mines: 1.6 m behind the kart's centre
    float speedScale = 0, steerScale = 0;      // Spike Ring: 1.25 (topSpeed and boostTopSpeed), 1.3 (steerRadius)
};
//   Stinger      {.ammo 120, .cooldownTicks 3, .damage 1, .range 30, .fullDamageRange 10, .coneCos 0.81915204f,
//                 .falloffEnd256 128}
//   TriRockets   {.ammo 3, .cooldownTicks 15, .windupTicks 6, .flightTicks 180, .speed 35, .damage 45,
//                 .splashDamage 20, .splashRadius 2.5}
//   PocketMines  {.ammo 3, .cooldownTicks 15, .damage 100, .dropBehind 1.6}
//   SpikeRing    {.ammo 1, .cooldownTicks 360, .speedScale 1.25, .steerScale 1.3}
// None, and any value no weapon has (a corrupt snapshot's), give the all-zero definition.
[[nodiscard]] const WeaponDef& weaponDef(WeaponKind k);

// The Spike Ring is on: pressed, so ammo 0, and its 360-tick cooldown still running (D5). Counting the press tick,
// that is 360 ticks: the press sets the cooldown to 360 and the same tick's timers count it once.
[[nodiscard]] constexpr bool spikeActive(const KartState& k)
{
    return k.weapon == static_cast<uint8_t>(WeaponKind::SpikeRing) && k.ammo == 0 && k.weaponCooldown > 0;
}

// The Stinger has started and has rounds left: it fires one every 3 ticks whatever the input (unstoppable).
[[nodiscard]] constexpr bool stingerFiring(const KartState& k)
{
    return k.weapon == static_cast<uint8_t>(WeaponKind::Stinger) && k.ammo > 0 && k.ammo < kStingerRounds;
}

// Where shots leave the kart: its centre plus 1.5 m along its forward (M1's kTestRocketMuzzle value, which stays in
// EntityPhase.cpp). Plain arithmetic, no floating-point guard of its own: the step calls it in the simulation's
// state, and presentation only draws with it.
[[nodiscard]] core::Vec3 muzzle(const KartState& k);

} // namespace kr::sim
