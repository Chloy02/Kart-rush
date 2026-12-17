// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/world/Arenas.hpp"

#include "core/FpEnv.hpp"
#include "core/Vec3.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchState.hpp"
#include "sim/world/ArenaFeatures.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <limits>
#include <span>
#include <variant>
#include <vector>

namespace kr::sim {

namespace {

struct Names {
    std::string_view name, title;
};
constexpr std::array<Names, kArenaCount> kNames{{
    {"proving-grounds", "Proving Grounds"},
    {"lava-isle", "Lava Isle"},
    {"sky-docks", "Sky Docks"},
    {"lock-yard", "Lock Yard"},
}};

constexpr int kMinLootPoints = 10;
constexpr float kFloorProbeUp = 2.0f, kFloorProbeDown = 2.5f, kFloorProbeRadius = 0.05f;
constexpr float kLootSpawnClearance = 3.0f;

struct Box {
    core::Vec3 min, max;
};

[[nodiscard]] bool inAny(std::span<const Box> boxes, core::Vec3 p)
{
    return std::any_of(boxes.begin(), boxes.end(), [p](const Box& b) { return inBox(b.min, b.max, p); });
}

// A cast from kFloorProbeUp above p down to kFloorProbeDown below it meets a surface that faces up.
[[nodiscard]] bool floorUnder(const PhysicsWorld& world, core::Vec3 p)
{
    HitList hits;
    world.castSphere(kFloorProbeRadius, p + core::Vec3{0.0f, kFloorProbeUp, 0.0f},
                     core::Vec3{0.0f, -(kFloorProbeUp + kFloorProbeDown), 0.0f}, hits);
    for (int i = 0; i < hits.count; ++i) {
        if (hits.hits[static_cast<std::size_t>(i)].normal.y > 0.5f) {
            return true;
        }
    }
    return false;
}

// The x-z bounds of every part: min in x and z, then max.
struct Footprint {
    float x0 = std::numeric_limits<float>::max(), z0 = std::numeric_limits<float>::max();
    float x1 = std::numeric_limits<float>::lowest(), z1 = std::numeric_limits<float>::lowest();
    void add(core::Vec3 p)
    {
        x0 = std::min(x0, p.x), z0 = std::min(z0, p.z), x1 = std::max(x1, p.x), z1 = std::max(z1, p.z);
    }
    [[nodiscard]] bool holds(core::Vec3 p) const { return p.x >= x0 && p.x <= x1 && p.z >= z0 && p.z <= z1; }
};

[[nodiscard]] Footprint footprintOf(const ArenaDef& a)
{
    Footprint f;
    for (const ArenaPart& part : a.parts) {
        if (const auto* box = std::get_if<BoxPart>(&part)) {
            f.add(box->center - box->halfExtents);
            f.add(box->center + box->halfExtents);
        } else if (const auto* wedge = std::get_if<WedgePart>(&part)) {
            f.add(wedge->origin - core::Vec3{0.0f, 0.0f, wedge->halfWidth});
            f.add(wedge->origin + core::Vec3{wedge->length, 0.0f, wedge->halfWidth});
        } else {
            for (const Grid& g : std::get<MeshPart>(part).grids) {
                const core::Vec3 u = g.du * static_cast<float>(g.nu), v = g.dv * static_cast<float>(g.nv);
                f.add(g.origin);
                f.add(g.origin + u);
                f.add(g.origin + v);
                f.add(g.origin + u + v);
            }
        }
    }
    return f;
}

} // namespace

ArenaDef arenaDef(ArenaId id)
{
    switch (id) {
    case ArenaId::ProvingGrounds:
        return provingGrounds();
    case ArenaId::LavaIsle:
        return lavaIsle();
    case ArenaId::SkyDocks:
        return skyDocks();
    case ArenaId::LockYard:
        return lockYard();
    }
    return {};
}

std::optional<ArenaId> parseArenaName(std::string_view kebab)
{
    for (std::size_t i = 0; i < kNames.size(); ++i) {
        if (kNames[i].name == kebab) {
            return static_cast<ArenaId>(i);
        }
    }
    return std::nullopt;
}

std::string_view arenaName(ArenaId id)
{
    const auto i = static_cast<std::size_t>(id);
    return i < kNames.size() ? kNames[i].name : std::string_view{};
}

std::string_view arenaTitle(ArenaId id)
{
    const auto i = static_cast<std::size_t>(id);
    return i < kNames.size() ? kNames[i].title : std::string_view{};
}

std::string validateArena(const ArenaDef& a, const HandlingDef& h)
{
    const core::ScopedSimFpState fpState;
    const std::size_t loot = a.lootPoints.size();
    if (loot < static_cast<std::size_t>(kMinLootPoints) || loot > static_cast<std::size_t>(kMaxLootBoxes)) {
        return std::to_string(loot) + " loot points (10 to 16)"; // before the world: it asserts at most 16
    }
    std::vector<Box> features;
    for (const HazardBox& b : a.features.hazards) {
        features.push_back({b.min, b.max});
    }
    for (const JumpPad& b : a.features.pads) {
        features.push_back({b.min, b.max});
    }
    for (const Teleporter& b : a.features.teleporters) {
        features.push_back({b.min, b.max});
    }
    const core::Vec3 ride{0.0f, rideHeight(h), 0.0f};
    const PhysicsWorld world(a, h);
    // A point a kart stands on: floor under it, and neither the point nor the kart's centre in a feature box.
    const auto standing = [&](core::Vec3 p, const std::string& what) -> std::string {
        if (!floorUnder(world, p)) {
            return what + ": no floor within 2.5 m under it";
        }
        if (inAny(features, p) || inAny(features, p + ride)) {
            return what + ": inside a feature box";
        }
        return {};
    };

    for (std::size_t i = 0; i < a.spawns.size(); ++i) {
        if (std::string problem = standing(a.spawns[i].ground, "spawn " + std::to_string(i)); !problem.empty()) {
            return problem;
        }
    }
    for (std::size_t i = 0; i < loot; ++i) {
        const std::string what = "loot point " + std::to_string(i);
        if (std::string problem = standing(a.lootPoints[i], what); !problem.empty()) {
            return problem;
        }
        for (std::size_t s = 0; s < a.spawns.size(); ++s) {
            if (core::lengthSq(a.lootPoints[i] - a.spawns[s].ground) < kLootSpawnClearance * kLootSpawnClearance) {
                return what + ": under 3 m from spawn " + std::to_string(s);
            }
        }
    }
    for (std::size_t i = 0; i < a.features.teleporters.size(); ++i) {
        const std::string what = "teleporter " + std::to_string(i) + "'s exit";
        if (std::string problem = standing(a.features.teleporters[i].exitGround, what); !problem.empty()) {
            return problem;
        }
    }
    const Footprint footprint = footprintOf(a);
    for (std::size_t i = 0; i < a.props.size(); ++i) {
        if (!footprint.holds(a.props[i].ground)) {
            return "prop " + std::to_string(i) + ": outside the arena's footprint";
        }
    }
    return {};
}

} // namespace kr::sim
