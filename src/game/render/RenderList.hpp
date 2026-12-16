// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the renderer draws this frame, in our own types: PracticeScreen fills it between pumps (rule P5), and the
// renderer never reads the simulation.
#pragma once

#include "core/Pose.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "game/render/Particles.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/world/EntityState.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace kr::game {

struct KartDraw {
    core::Pose pose;
    uint8_t seat = 0;
    bool wrecked = false;   // drawn darkened (D22)
    bool shielded = false;  // a glowing ring on the ground under it (D22)
    bool spiked = false;    // the Spike Ring's hoop around it (D20)
    bool frozen = false;    // M6: drawn iced over (D13)
    bool overdrive = false; // M6: a hot ring on the ground under it (D14)
};

// An entity, one tick behind the newest prediction as karts are (D17).
struct EntityDraw {
    sim::EntityKind kind = sim::EntityKind::None;
    core::Vec3 position, velocity;
    core::Quat rotation; // a rocket's +Z along its flight (its owner's forward while arming); identity otherwise
    uint8_t ownerSeat = 0;
    bool arming = false; // a Tri-Rocket in its wind-up, riding its owner's muzzle (D6)
};

// A ready loot box's supply crystal (D20), 0.9 m above its point, turning slowly.
struct LootDraw {
    core::Vec3 position;
    bool ready = true; // only ready boxes are listed
    float yawRad = 0;
};

// A Stinger round's tracer, in the seat's colour (D20). PracticeScreen adds them from MatchFeed's Tracer cues.
struct TracerDraw {
    core::Vec3 from, to;
    uint8_t seat = 0;
};

struct RenderList {
    std::vector<KartDraw> karts;
    std::vector<EntityDraw> entities;
    std::vector<LootDraw> loot;
    std::vector<TracerDraw> tracers;
    std::span<const Particle> particles; // ParticleSystem::particles(), set by PracticeScreen; valid until its update
};

// A seat's pose to draw (PredictedClient::renderPose), and whether the seat holds a kart.
struct SeatPose {
    bool active = false;
    core::Pose pose;
};

// One KartDraw per active seat, in seat order. A pose with a non-finite component is left out, and logged once.
[[nodiscard]] RenderList buildRenderList(std::span<const SeatPose, sim::kMaxKarts> seats);

// The same karts with their wreck, shield, spike, frozen and Overdrive flags from `predicted`, plus its entities and
// its ready loot boxes (M3). An entity is drawn at position + velocity · kDt · (alpha − 1), and an arming rocket at
// muzzle() of its owner's drawn pose (seats). Box i stands 0.9 m above lootPoints[i] (ArenaDef::lootPoints; pass none
// with combat off) while lootReady. alpha is PredictedClient::renderAlpha's. An entity with a non-finite position is
// left out.
[[nodiscard]] RenderList buildRenderList(std::span<const SeatPose, sim::kMaxKarts> seats,
                                         const sim::WorldState& predicted, float alpha,
                                         std::span<const core::Vec3> lootPoints);

} // namespace kr::game
