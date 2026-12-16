// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The looks of what is neither a kart nor the arena (D20): rockets, mines, the loot box's supply crystal and the Spike
// Ring. Our own low-poly shapes, each one small MeshData (under 400 triangles) that the renderer uploads once.
#pragma once

#include "game/render/MeshData.hpp"
#include "sim/world/EntityState.hpp"

namespace kr::game {

// Entity space: origin at the sim's entity position, +Z forward, +Y up. A projectile kind is a rocket along +Z; a trap
// or deployable kind is a mine resting with its base at y = -radius (kindDef). M6's own looks: the Shell an iron ball
// with a fuse, the FrostShot an ice bolt along +Z, and the Sentry a turret standing on its base at y = -radius. None
// and unknown kinds: an empty mesh.
[[nodiscard]] MeshData buildEntityMesh(sim::EntityKind kind);

// The supply crystal: an amber octahedron with no mark, centred on its origin, about 1.1 m tall.
[[nodiscard]] MeshData buildLootMesh();

// The Spike Ring, in kart space: a hoop of `radius` m about the kart's centre, level with it, with spikes outwards.
[[nodiscard]] MeshData buildSpikeRingMesh(float radius);

} // namespace kr::game
