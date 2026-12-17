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

// M6's arena features (D4-D6), judged on a live kart's centre by point-in-box, min inclusive and max exclusive
// (ArenaFeatures.hpp). They hold no state and emit no events. Proving Grounds has none (D7).
enum class HazardKind : uint8_t { Lava = 1, Void = 2 };
// A kart whose centre is inside one has fallen out, as below kEntityKillHeight (D4).
struct HazardBox {
    core::Vec3 min, max;
    HazardKind kind = HazardKind::Void;
};
// A live, kGrounded kart whose centre is inside gets velocity = launch (m/s, world; D5).
struct JumpPad {
    core::Vec3 min, max;
    core::Vec3 launch;
};
// A live kart whose centre is inside moves to exitGround + rideHeight, facing exitYawRad (D6). Every exit lies outside
// every teleporter box (validateArena), so it never ping-pongs.
struct Teleporter {
    core::Vec3 min, max;
    core::Vec3 exitGround;
    float exitYawRad = 0;
};
struct ArenaFeatures {
    std::vector<HazardBox> hazards;
    std::vector<JumpPad> pads;
    std::vector<Teleporter> teleporters;
};

// Visual only (D9): the sim and the navmesh ignore props.
enum class PropKind : uint8_t { Rock, Pillar, Barrel, Crate, Buoy, Lamp, Count };
struct PropPlacement {
    PropKind kind;
    core::Vec3 ground;
    float yawRad = 0, scale = 1;
};

struct ArenaDef {
    std::string name;
    std::vector<ArenaPart> parts;
    std::array<SpawnPoint, kMaxKarts> spawns{};
    // M3: where the loot boxes stand, on the floor; box i is MatchState::lootReadyTick[i]. At most kMaxLootBoxes (16).
    std::vector<core::Vec3> lootPoints;
    ArenaFeatures features;           // M6 (D4-D6); empty in Proving Grounds
    std::vector<PropPlacement> props; // M6 (D9); empty in Proving Grounds
    // v1.2: the bots' arena driving (ADR-006: M6 FX1 to M7's ground map and drive, v1.2's route commitment and
    // corridor turns). Off, the bots drive as M4's (Proving Grounds, byte for byte); an arena opts in, hazards or not.
    bool arenaDriving = false;
};

} // namespace kr::sim
