// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/render/ShadowBox.hpp"

#include <cmath>

namespace kr::game {

namespace {

// raylib's MatrixLookAt: z points back from the target to the eye, x is up x z, and y is z x x.
struct Axes {
    core::Vec3 x, y, z;
};

Axes lightAxes(const ShadowBox& box)
{
    const core::Vec3 z = core::normalized(box.eye - box.target);
    const core::Vec3 x = core::normalized(core::cross(box.up, z));
    return {x, core::cross(z, x), z};
}

} // namespace

core::Vec3 toLightSpace(const ShadowBox& box, core::Vec3 world)
{
    const Axes a = lightAxes(box);
    const core::Vec3 d = world - box.eye;
    return {core::dot(a.x, d), core::dot(a.y, d), -core::dot(a.z, d)};
}

core::Vec3 shadowFocus(const CameraView& camera)
{
    const core::Vec3 ahead = camera.target - camera.eye;
    return camera.target + core::normalized(core::Vec3{ahead.x, 0.0f, ahead.z}) * kShadowAheadM;
}

ShadowBox fitShadowBox(core::Vec3 sunDir, core::Vec3 arenaMin, core::Vec3 arenaMax, const CameraView& camera,
                       int mapSize)
{
    // The light's view depends on the arena alone, never on the camera.
    const core::Vec3 sun = core::normalized(sunDir);
    ShadowBox box;
    box.target = (arenaMin + arenaMax) * 0.5f;
    box.eye = box.target - sun * core::length(arenaMax - arenaMin);
    box.up = std::abs(sun.y) > 0.99f ? core::Vec3{0.0f, 0.0f, 1.0f} : core::Vec3{0.0f, 1.0f, 0.0f};
    box.texelM = kShadowBoxM / static_cast<float>(mapSize);

    box.nearM = INFINITY;
    box.farM = -INFINITY;
    for (int i = 0; i < 8; ++i) {
        const core::Vec3 corner{(i & 1) != 0 ? arenaMax.x : arenaMin.x, (i & 2) != 0 ? arenaMax.y : arenaMin.y,
                                (i & 4) != 0 ? arenaMax.z : arenaMin.z};
        const float depth = toLightSpace(box, corner).z;
        box.nearM = std::fmin(box.nearM, depth);
        box.farM = std::fmax(box.farM, depth);
    }
    box.nearM -= kShadowDepthMarginM;
    box.farM += kShadowDepthMarginM;

    // The focus, snapped down to a whole texel, in doubles: for a power-of-two map every bound is then exactly a whole
    // number of texels, and the box moves only by whole texels, so the shadows' edges hold still.
    const core::Vec3 focus = toLightSpace(box, shadowFocus(camera));
    const auto texel = static_cast<double>(box.texelM);
    const double half = static_cast<double>(kShadowBoxM) / 2.0;
    const double x = std::floor(static_cast<double>(focus.x) / texel) * texel;
    const double y = std::floor(static_cast<double>(focus.y) / texel) * texel;
    box.left = static_cast<float>(x - half);
    box.right = static_cast<float>(x + half);
    box.bottom = static_cast<float>(y - half);
    box.top = static_cast<float>(y + half);
    return box;
}

} // namespace kr::game
