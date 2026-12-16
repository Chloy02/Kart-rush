// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/render/RenderList.hpp"

#include "core/Log.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchState.hpp"
#include "sim/match/Weapons.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace kr::game {

namespace {

bool finite(const core::Pose& p)
{
    return std::isfinite(p.position.x) && std::isfinite(p.position.y) && std::isfinite(p.position.z) &&
           std::isfinite(p.rotation.x) && std::isfinite(p.rotation.y) && std::isfinite(p.rotation.z) &&
           std::isfinite(p.rotation.w);
}

constexpr float kLootLiftM = 0.9f;
constexpr sim::Tick kLootTurnTicks = 6 * sim::kTickHz; // one slow turn every 6 s

// The shortest turn of +Z onto the unit vector d; straight back is half a turn about +Y, and no direction is none.
core::Quat facing(core::Vec3 d)
{
    if (d.z < -0.9999f) {
        return {0.0f, 1.0f, 0.0f, 0.0f};
    }
    return core::normalized(core::Quat{-d.y, d.x, 0.0f, 1.0f + d.z}); // (+Z x d, 1 + +Z . d)
}

} // namespace

RenderList buildRenderList(std::span<const SeatPose, sim::kMaxKarts> seats)
{
    static bool logged = false; // main thread only (rule P3)
    RenderList list;
    list.karts.reserve(seats.size());
    for (size_t seat = 0; seat < seats.size(); ++seat) {
        if (!seats[seat].active) {
            continue;
        }
        if (!finite(seats[seat].pose)) {
            if (!logged) {
                logged = true;
                KR_LOG_WARN("seat %zu has a non-finite pose: not drawn (logged once)", seat);
            }
            continue;
        }
        list.karts.push_back({seats[seat].pose, static_cast<uint8_t>(seat)});
    }
    return list;
}

RenderList buildRenderList(std::span<const SeatPose, sim::kMaxKarts> seats, const sim::WorldState& predicted,
                           float alpha, std::span<const core::Vec3> lootPoints)
{
    RenderList list = buildRenderList(seats);
    for (KartDraw& draw : list.karts) {
        const sim::KartState& k = predicted.karts[draw.seat];
        draw.wrecked = k.life == sim::LifeState::Wrecked;
        draw.shielded = k.invulnTicks > 0;
        draw.spiked = sim::spikeActive(k);
        draw.frozen = sim::frozen(k);
        draw.overdrive = sim::overdriveActive(k);
    }

    const uint32_t count = std::min<uint32_t>(predicted.entityCount, sim::kMaxEntities);
    for (uint32_t i = 0; i < count; ++i) {
        const sim::EntityState& e = predicted.entities[i];
        if (e.kind == sim::EntityKind::None) {
            continue;
        }
        EntityDraw draw{e.kind,      e.position + e.velocity * (sim::kDt * (alpha - 1.0f)),
                        e.velocity,  {},
                        e.ownerSeat, (e.flags & sim::kEntityArming) != 0};
        if (draw.arming) { // on the muzzle of the kart as drawn, which already blends its last two ticks
            if (e.ownerSeat >= seats.size() || !seats[e.ownerSeat].active) {
                continue;
            }
            sim::KartState owner = predicted.karts[e.ownerSeat];
            owner.position = seats[e.ownerSeat].pose.position;
            owner.orientation = seats[e.ownerSeat].pose.rotation;
            draw.position = sim::muzzle(owner);
            draw.rotation = owner.orientation;
        } else if (sim::kindDef(e.kind).cls == sim::EntityClass::Projectile) {
            draw.rotation = facing(core::normalized(e.velocity));
        }
        if (finite({draw.position, draw.rotation})) {
            list.entities.push_back(draw);
        }
    }

    const float yaw = 2.0f * std::numbers::pi_v<float> * (static_cast<float>(predicted.tick % kLootTurnTicks) + alpha) /
                      static_cast<float>(kLootTurnTicks);
    const size_t boxes = std::min(lootPoints.size(), static_cast<size_t>(sim::kMaxLootBoxes));
    for (size_t box = 0; box < boxes; ++box) {
        if (sim::lootReady(predicted.match, static_cast<int>(box), predicted.tick)) {
            list.loot.push_back({lootPoints[box] + core::Vec3{0.0f, kLootLiftM, 0.0f}, true, yaw});
        }
    }
    return list;
}

} // namespace kr::game
