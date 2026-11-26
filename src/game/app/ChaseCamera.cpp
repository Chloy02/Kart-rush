// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/app/ChaseCamera.hpp"

namespace kr::game {

CameraView ChaseCamera::update(const core::Pose& kart, float /*dtSeconds*/)
{
    // Placeholder until Task 3: D13's offsets behind the kart's facing on the ground plane, with no smoothing.
    constexpr core::Vec3 kUp{0.0f, 1.0f, 0.0f};
    core::Vec3 forward = rotate(kart.rotation, {0.0f, 0.0f, 1.0f});
    forward.y = 0.0f;
    forward = normalized(forward);
    if (forward == core::Vec3{}) {
        forward = {0.0f, 0.0f, 1.0f}; // pointing straight up or down: any heading will do
    }
    CameraView view;
    view.eye = kart.position - forward * 5.5f + kUp * 2.2f;
    view.target = kart.position + forward * 2.0f + kUp * 1.0f;
    return view;
}

void ChaseCamera::reset() {}

} // namespace kr::game
