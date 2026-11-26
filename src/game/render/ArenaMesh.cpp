// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/render/ArenaMesh.hpp"

#include <algorithm>
#include <utility>
#include <variant>

namespace kr::game {

ArenaVisual buildArenaVisual(const sim::ArenaDef& arena)
{
    // Placeholder until Task 5: one quad over the extent of the floor, the first grid that faces up.
    constexpr Rgba8 kFloor{96, 140, 92, 255};
    ArenaVisual visual;
    for (const sim::ArenaPart& part : arena.parts) {
        const auto* mesh = std::get_if<sim::MeshPart>(&part);
        if (mesh == nullptr) {
            continue;
        }
        for (const sim::Grid& g : mesh->grids) {
            if (g.normal.y < 0.5f) {
                continue;
            }
            const core::Vec3 u = g.du * static_cast<float>(g.nu), v = g.dv * static_cast<float>(g.nv);
            ArenaChunk chunk;
            chunk.castsShadow = false; // floor level
            visual.boundsMin = visual.boundsMax = g.origin;
            for (const core::Vec3 corner : {g.origin, g.origin + u, g.origin + u + v, g.origin + v}) {
                chunk.mesh.vertices.push_back({corner, g.normal, kFloor});
                visual.boundsMin = {std::min(visual.boundsMin.x, corner.x), std::min(visual.boundsMin.y, corner.y),
                                    std::min(visual.boundsMin.z, corner.z)};
                visual.boundsMax = {std::max(visual.boundsMax.x, corner.x), std::max(visual.boundsMax.y, corner.y),
                                    std::max(visual.boundsMax.z, corner.z)};
            }
            // Counter-clockwise seen from the side the normal points to.
            const bool ccw = dot(cross(u, v), g.normal) > 0.0f;
            chunk.mesh.indices =
                ccw ? std::vector<uint16_t>{0, 1, 2, 0, 2, 3} : std::vector<uint16_t>{0, 2, 1, 0, 3, 2};
            visual.chunks.push_back(std::move(chunk));
            return visual;
        }
    }
    return visual;
}

} // namespace kr::game
