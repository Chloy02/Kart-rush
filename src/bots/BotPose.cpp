// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "bots/BotPose.hpp"

#include "core/DetMath.hpp"
#include "core/Quat.hpp"
#include "sim/SimTypes.hpp"

namespace kr::bots {

PlannedPose plannedPose(const sim::KartState& k, int aheadTicks)
{
    const float t = static_cast<float>(aheadTicks) * sim::kDt;
    const core::Vec3 nose = core::rotate(k.orientation, core::Vec3{0.0f, 0.0f, 1.0f});
    core::Vec3 now = core::normalized(core::Vec3{nose.x, 0.0f, nose.z});
    if (now == core::Vec3{}) {
        now = {0.0f, 0.0f, 1.0f};
    }
    // A turn of a about +y takes yaw to yaw + a, as yawRotation's (sin yaw, 0, cos yaw) does.
    float s = 0.0f, c = 0.0f;
    core::det::sinCos(k.angularVelocity.y * t, s, c);
    const core::Vec3 forward{now.x * c + now.z * s, 0.0f, now.z * c - now.x * s};
    return {k.position + k.velocity * t,
            forward,
            {forward.z, 0.0f, -forward.x},
            k.velocity.x * now.x + k.velocity.z * now.z};
}

} // namespace kr::bots
