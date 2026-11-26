// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/render/KartMesh.hpp"

#include <array>

namespace kr::game {

MeshData buildKartMesh(const sim::HandlingDef& h, uint8_t seat)
{
    // Placeholder until Task 5: the box around the chassis capsule, in a colour per seat.
    constexpr std::array<Rgba8, 8> kSeatColors{{{220, 60, 50, 255},
                                                {50, 110, 220, 255},
                                                {240, 200, 40, 255},
                                                {60, 170, 80, 255},
                                                {240, 140, 40, 255},
                                                {150, 80, 200, 255},
                                                {40, 190, 200, 255},
                                                {230, 110, 170, 255}}};
    const core::Vec3 half{h.chassisRadius, h.chassisRadius, h.chassisHalfLen + h.chassisRadius};
    const Rgba8 color = kSeatColors[seat % kSeatColors.size()];
    // Each face: its outward normal n, then two axes s and t with s x t = n.
    constexpr std::array<std::array<core::Vec3, 3>, 6> kFaces{{
        {{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}},
        {{{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}}},
        {{{0, 1, 0}, {0, 0, 1}, {1, 0, 0}}},
        {{{0, -1, 0}, {1, 0, 0}, {0, 0, 1}}},
        {{{0, 0, 1}, {1, 0, 0}, {0, 1, 0}}},
        {{{0, 0, -1}, {0, 1, 0}, {1, 0, 0}}},
    }};
    const auto scaled = [&half](core::Vec3 axis) {
        return core::Vec3{axis.x * half.x, axis.y * half.y, axis.z * half.z};
    };
    MeshData mesh;
    for (const auto& [n, s, t] : kFaces) {
        const auto first = static_cast<uint16_t>(mesh.vertices.size());
        for (const float signS : {-1.0f, 1.0f}) {
            for (const float signT : {-1.0f, 1.0f}) {
                mesh.vertices.push_back({scaled(n + s * signS + t * signT), n, color});
            }
        }
        // The corners went -s-t, -s+t, +s-t, +s+t: these two triangles are counter-clockwise seen from outside.
        for (const int i : {0, 2, 3, 0, 3, 1}) {
            mesh.indices.push_back(static_cast<uint16_t>(first + i));
        }
    }
    return mesh;
}

} // namespace kr::game
