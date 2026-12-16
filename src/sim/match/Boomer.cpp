// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Boomer's shell (M6 D12). It only spawns: the bookkeeping is fireWeapons', and the lob, the hit and the blast are
// the entity phase's (world/EntityPhase.cpp).
#include "sim/match/MatchPhases.hpp"
#include "sim/match/Weapons.hpp"

#include <cstdint>

namespace kr::sim {

// Frost.cpp's.
void spawnArmingProjectile(WorldState& w, uint8_t seat, EntityKind kind, uint16_t aux, EventBuffer& events);

// The shell carries its charge to the launch in aux's high byte, above the wind-up: the lob is aimed then.
void fireShell(WorldState& w, uint8_t seat, uint8_t charge, EventBuffer& events)
{
    const auto aux = static_cast<uint16_t>(weaponDef(WeaponKind::Boomer).windupTicks | (charge << 8));
    spawnArmingProjectile(w, seat, EntityKind::Shell, aux, events);
}

} // namespace kr::sim
