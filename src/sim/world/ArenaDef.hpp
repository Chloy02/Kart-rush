// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// An arena as data (ADR-001): static parts that PhysicsWorld turns into Jolt bodies, created in `parts` order so that
// body ids, and so every sorted query, are the same on every peer (ADR-002), plus a spawn point per seat. Coordinates
// are world metres: x east, y up, z north.
#pragma once

#include "core/Vec3.hpp"
#include "sim/SimTypes.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace kr::sim {

// An axis-aligned rectangle in the ground plane.
struct Rect {
    float x0, z0, x1, z1;
};

// DensePatch: S1 arena.cpp's ±1.5 cm hash noise on a grid's heights.
enum class HeightNoise : uint8_t { None, DensePatch };

// nu × nv quads from origin along du and dv, triangulated (S1 arena.cpp's grid()). jitter and seed move the interior
// vertices within the grid's plane (S1's sliver triangles); `holes` are ground-plane rectangles the grid leaves open;
// noise displaces the heights.
struct Grid {
    core::Vec3 origin, du, dv;
    int nu = 0, nv = 0;
    core::Vec3 normal;
    float jitter = 0;
    uint32_t seed = 0;
    std::vector<Rect> holes;
    HeightNoise noise = HeightNoise::None;
};

struct BoxPart {
    core::Vec3 center, halfExtents;
};

// S1's ramp: a wedge that rises along +X from origin to a vertical lip.
struct WedgePart {
    core::Vec3 origin;
    float length, halfWidth, angleDeg;
};

// One MeshShape body made of grids.
struct MeshPart {
    std::vector<Grid> grids;
};

using ArenaPart = std::variant<BoxPart, WedgePart, MeshPart>;

// Karts are placed at ground + rideHeight, facing yawRad.
struct SpawnPoint {
    core::Vec3 ground;
    float yawRad = 0;
};

struct ArenaDef {
    std::string name;
    std::vector<ArenaPart> parts;
    std::array<SpawnPoint, kMaxKarts> spawns{};
    // M3: where the loot boxes stand, on the floor; box i is MatchState::lootReadyTick[i]. At most kMaxLootBoxes (16).
    std::vector<core::Vec3> lootPoints;
};

} // namespace kr::sim
