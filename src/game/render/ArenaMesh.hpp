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

#include <vector>

namespace kr::game {

struct ArenaChunk {
    MeshData mesh;
    bool castsShadow = true;
};

struct ArenaVisual {
    std::vector<ArenaChunk> chunks;
    core::Vec3 boundsMin, boundsMax; // of the drawn vertices; zero for an arena with none
};

[[nodiscard]] ArenaVisual buildArenaVisual(const sim::ArenaDef& arena);

} // namespace kr::game
