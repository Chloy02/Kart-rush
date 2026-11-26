// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The arena's look, built from the same ArenaDef as its collision shapes (ADR-001), so that what is drawn is what is
// driven on. Until Task 5 implements it, one quad over the floor grid's extent.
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
    core::Vec3 boundsMin, boundsMax;
};

[[nodiscard]] ArenaVisual buildArenaVisual(const sim::ArenaDef& arena);

} // namespace kr::game
