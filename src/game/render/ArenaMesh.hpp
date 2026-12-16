// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The arena's look, built from the same ArenaDef as its collision shapes (ADR-001), so that what is drawn is what is
// driven on (the tests cast the same rays at both). Colours come from each part's kind and size (D18). The chunks are
// each a MeshData the renderer accepts: the floor-level grids, which cast no shadow, then everything else, which does.
#pragma once

#include "core/Vec3.hpp"
#include "game/render/MeshData.hpp"
#include "sim/world/ArenaDef.hpp"

#include <array>
#include <string_view>
#include <vector>

namespace kr::game {

// An arena's light and sky (M6 D10). The defaults are Proving Grounds' look, the renderer's constants before M6 (D7).
struct SceneLook {
    std::array<float, 3> sunDir{0.55f, -1.0f, 0.35f};   // the way sunlight travels, any length
    std::array<float, 3> sunColor{0.80f, 0.76f, 0.68f}; // linear RGB
    std::array<float, 3> skyLight{0.56f, 0.62f, 0.76f}; // the hemisphere's ambient, from above
    Rgba8 fog{178, 217, 250, 255};                      // also the sky at the horizon, and the void below
    Rgba8 skyTop{98, 166, 246, 255};
    float fogNear = 55.0f, fogFar = 210.0f; // m
};

// One prop drawn by the instanced path (M6 D9), as uploaded: vec4(position, scale) and vec2(sin, cos) of its yaw.
struct PropInstance {
    core::Vec3 position; // its ground point, world space
    float scale = 1.0f, sinYaw = 0.0f, cosYaw = 1.0f;
};
static_assert(sizeof(PropInstance) == 24); // uploaded as it is

// Every prop of one kind: one mesh, drawn once per pass for all its instances.
struct PropBatch {
    MeshData mesh;
    std::vector<PropInstance> instances;
};

struct ArenaChunk {
    MeshData mesh;
    bool castsShadow = true;
};

struct ArenaVisual {
    std::vector<ArenaChunk> chunks;
    core::Vec3 boundsMin, boundsMax; // of the drawn vertices; zero for an arena with none
    SceneLook look;                  // sceneLookFor(arena.name)
    std::vector<PropBatch> props;    // one per PropKind present; none in Proving Grounds
};

[[nodiscard]] ArenaVisual buildArenaVisual(const sim::ArenaDef& arena);

// The look of the arena of that name (ArenaDef::name): D10's for Lava Isle and Sky Docks, SceneLook{} for any other.
// Declared by M6 Task 2; Task 6 defines it in ArenaMesh.cpp, and nothing calls it before then.
[[nodiscard]] SceneLook sceneLookFor(std::string_view arenaName);

} // namespace kr::game
