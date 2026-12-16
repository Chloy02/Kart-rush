// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/world/EntityState.hpp"

#include <array>
#include <cstddef>

namespace kr::sim {

namespace {

// Indexed by EntityKind. constexpr, so it is constant-initialised data: kr_sim has no static initialiser to run
// before main() (M0 R14).
constexpr std::array<EntityKindDef, 10> kKindDefs{{
    {EntityClass::Projectile, 0.0f, 0.0f, 0, false, false},    // None: all zero
    {EntityClass::Projectile, 0.25f, 0.0f, 180, false, false}, // TestRocket
    {EntityClass::Projectile, 0.25f, 0.5f, 600, true, false},  // TestBouncer
    {EntityClass::Trap, 0.40f, 0.0f, 1800, false, true},       // TestMine
    {EntityClass::Deployable, 0.50f, 0.0f, 600, false, true},  // TestTurret
    {EntityClass::Projectile, 0.25f, 0.0f, 186, false, true},  // Rocket (M3): 6 arming + 180 flying
    {EntityClass::Trap, 0.40f, 1.0f, 1800, false, true},       // Mine (M3)
    {EntityClass::Projectile, 0.30f, 1.0f, 246, false, true},  // Shell (M6): 6 arming + 240 flying
    {EntityClass::Projectile, 0.25f, 0.0f, 126, false, true},  // FrostShot (M6): 6 arming + 120 flying
    {EntityClass::Deployable, 0.50f, 1.0f, 600, false, true},  // Sentry (M6)
}};
static_assert(static_cast<std::size_t>(EntityKind::Sentry) + 1 == kKindDefs.size());

} // namespace

const EntityKindDef& kindDef(EntityKind k)
{
    const auto index = static_cast<std::size_t>(k);
    return index < kKindDefs.size() ? kKindDefs[index] : kKindDefs[0];
}

} // namespace kr::sim
