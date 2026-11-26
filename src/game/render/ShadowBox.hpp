// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The sun's shadow frustum (D11): a 120 m square that follows the camera, in a light view fixed for the arena. Pure
// maths in our types (rule P6); Renderer.cpp turns it into raylib's MatrixLookAt and MatrixOrtho, whose conventions
// toLightSpace follows. Only the square's x and y bounds move, and only in whole shadow texels, so a moving camera
// never makes the shadows' edges shimmer.
#pragma once

#include "core/Vec3.hpp"
#include "game/app/ChaseCamera.hpp"

namespace kr::game {

inline constexpr float kShadowBoxM = 120.0f;  // the square's side
inline constexpr float kShadowAheadM = 40.0f; // its centre, ahead of the camera's target: 20 m behind to 100 m ahead
inline constexpr float kShadowDepthMarginM = 10.0f;

struct ShadowBox {
    // The light's view, fixed for the arena: from eye, looking at target, with up.
    core::Vec3 eye, target, up;
    // The orthographic bounds in the light's view space (toLightSpace's x and y), whole texels.
    float left = 0, right = 0, bottom = 0, top = 0;
    // The depth range: distances in front of the eye, over the arena's bounds.
    float nearM = 0, farM = 0;
    float texelM = 0; // one shadow-map texel, in metres
};

// sunDir is the way the light travels (any length); the arena's bounds are its axis-aligned box.
[[nodiscard]] ShadowBox fitShadowBox(core::Vec3 sunDir, core::Vec3 arenaMin, core::Vec3 arenaMax,
                                     const CameraView& camera, int mapSize);
// Where the box is centred for `camera`: its target moved kShadowAheadM along its horizontal forward.
[[nodiscard]] core::Vec3 shadowFocus(const CameraView& camera);
// `world` in the light's view space, as raylib's MatrixLookAt makes it, except that z is the distance in front of the
// eye (MatrixOrtho's near and far), not its negative.
[[nodiscard]] core::Vec3 toLightSpace(const ShadowBox& box, core::Vec3 world);

} // namespace kr::game
