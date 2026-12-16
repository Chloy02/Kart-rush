// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/world/ArenaFeatures.hpp"

#include "core/FpEnv.hpp"
#include "core/Quat.hpp"
#include "sim/Step.hpp"
#include "sim/WorldState.hpp"
#include "sim/world/EntityCollision.hpp"
#include "sim/world/PhysicsWorld.hpp"

#include <cassert>
#include <vector>

namespace kr::sim {

namespace {

// The first feature, in list order, whose box holds p; nullptr if none does.
template <typename Feature> [[nodiscard]] const Feature* firstAt(const std::vector<Feature>& features, core::Vec3 p)
{
    for (const Feature& f : features) {
        if (inBox(f.min, f.max, p)) {
            return &f;
        }
    }
    return nullptr;
}

} // namespace

const HazardBox* hazardAt(const ArenaFeatures& f, core::Vec3 p)
{
    return firstAt(f.hazards, p);
}

bool fellOut(const ArenaFeatures& f, const KartState& k)
{
    return k.position.y < kEntityKillHeight || hazardAt(f, k.position) != nullptr;
}

void stepArenaFeatures(const StepContext& ctx, WorldState& w)
{
    assert(core::simFpStateActive());
    const ArenaFeatures& f = ctx.world.features();
    for (KartState& k : w.karts) {
        if (!takesPartInEntityPhase(k)) {
            continue;
        }
        if (const Teleporter* t = firstAt(f.teleporters, k.position)) {
            // D6: the planar speed carries on along the exit's forward; the vertical part and the spin are dropped.
            const float speed = core::length(core::Vec3{k.velocity.x, 0.0f, k.velocity.z});
            k.position = t->exitGround + core::Vec3{0.0f, rideHeight(ctx.handling), 0.0f};
            k.orientation = yawRotation(t->exitYawRad);
            k.velocity = core::rotate(k.orientation, core::Vec3{0.0f, 0.0f, 1.0f}) * speed;
            k.angularVelocity = {};
        } else if ((k.flags & kGrounded) != 0) {
            if (const JumpPad* pad = firstAt(f.pads, k.position)) {
                k.velocity = pad->launch; // D5
            }
        }
    }
}

} // namespace kr::sim
