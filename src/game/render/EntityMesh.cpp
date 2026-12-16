// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/render/EntityMesh.hpp"

#include "core/Vec3.hpp"
#include "game/render/MeshBuilder.hpp"
#include "game/render/Palette.hpp"

#include <array>
#include <cmath>
#include <numbers>
#include <utility>
#include <vector>

namespace kr::game {

namespace {

using core::Vec3;

constexpr Rgba8 kRocketBody{232, 232, 238, 255}, kRocketNose{220, 62, 48, 255}, kRocketFin{70, 72, 84, 255};
constexpr Rgba8 kMineBody{64, 68, 76, 255}, kMineTop{96, 100, 108, 255}, kMineLight{255, 52, 40, 255};
constexpr Rgba8 kCrystal{255, 176, 36, 255}; // amber
constexpr Rgba8 kHoop{120, 124, 136, 255}, kSpike{214, 218, 228, 255};
// M6: the Boomer's shell, the Frost Blaster's shot and the Sentry turret.
constexpr Rgba8 kShellBody{58, 54, 64, 255}, kShellBand{255, 140, 40, 255}, kFuse{236, 214, 120, 255};
constexpr Rgba8 kFrostCore{150, 220, 255, 255}, kFrostTip{226, 246, 255, 255};
constexpr Rgba8 kSentryBase{70, 74, 86, 255}, kSentryHead{60, 150, 140, 255}, kSentryEye{255, 200, 60, 255};

MeshData finish(const MeshBuilder& b)
{
    std::vector<MeshData> parts = b.split();
    return std::move(parts.front()); // each is far below 65,535 vertices
}

// A prism (MeshBuilder's unit +Y) laid along +Z from z0: radius r across, length len. Right-handed: x cross y is -Y.
Xform alongZ(float r, float len, float z0)
{
    return {{r, 0.0f, 0.0f}, {0.0f, 0.0f, len}, {0.0f, -r, 0.0f}, {0.0f, 0.0f, z0}};
}

// The same, laid along -Z from z0.
Xform backZ(float r, float len, float z0)
{
    return {{r, 0.0f, 0.0f}, {0.0f, 0.0f, -len}, {0.0f, r, 0.0f}, {0.0f, 0.0f, z0}};
}

// An upright cylinder (MeshBuilder's prism) of radius r from y0.
Xform upright(float r, float y0)
{
    return {{r, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, r}, {0.0f, y0, 0.0f}};
}

// A dark iron ball with a hot band and a lit fuse, inside its 0.3 m sphere.
MeshData shell()
{
    MeshBuilder b;
    b.sphere(boxXform({}, {0.26f, 0.26f, 0.26f}), 12, 6, kShellBody);
    b.prism(upright(0.27f, -0.04f), 12, 1.0f, 1.0f, 0.08f, kShellBand, kShellBand, false, false);
    b.prism(upright(0.035f, 0.22f), 6, 1.0f, 1.0f, 0.12f, kShellBody, kShellBody, false, true);
    b.sphere(boxXform({0.0f, 0.37f, 0.0f}, {0.045f, 0.045f, 0.045f}), 6, 3, kFuse);
    return finish(b);
}

// A pointed ice bolt along +Z, bluer than it is red everywhere.
MeshData frostShot()
{
    MeshBuilder b;
    b.prism(alongZ(0.12f, 0.35f, 0.0f), 6, 1.0f, 0.0f, 1.0f, kFrostTip, kFrostCore, false, false);
    b.prism(backZ(0.12f, 0.25f, 0.0f), 6, 1.0f, 0.0f, 1.0f, kFrostCore, kFrostCore, false, false);
    b.sphere(boxXform({}, {0.09f, 0.09f, 0.09f}), 8, 4, kFrostTip);
    return finish(b);
}

// A turret on a squat base, its base at y = -radius where the sim rests it, its barrel along +Z.
MeshData sentry(float radius)
{
    MeshBuilder b;
    b.prism(upright(0.36f, -radius), 12, 1.0f, 0.8f, 0.16f, kSentryBase, kSentryBase, true, true);
    b.prism(upright(0.07f, 0.16f - radius), 8, 1.0f, 1.0f, 0.42f, kRocketFin, kRocketFin, false, false);
    b.box(boxXform({0.0f, 0.7f - radius, 0.0f}, {0.18f, 0.12f, 0.2f}), kSentryHead, kSentryHead);
    Xform barrel = alongZ(0.04f, 0.3f, 0.2f);
    barrel.t.y = 0.7f - radius; // out of the head's front
    b.prism(barrel, 6, 1.0f, 1.0f, 1.0f, kRocketFin, kRocketFin, false, true);
    b.sphere(boxXform({0.0f, 0.84f - radius, 0.06f}, {0.05f, 0.05f, 0.05f}), 6, 3, kSentryEye);
    return finish(b);
}

MeshData rocket()
{
    MeshBuilder b;
    b.prism(alongZ(0.11f, 0.55f, -0.35f), 8, 1.0f, 1.0f, 1.0f, kRocketBody, kRocketFin, true, false);
    b.prism(alongZ(0.11f, 0.25f, 0.2f), 8, 1.0f, 0.0f, 1.0f, kRocketNose, kRocketNose, false, false);
    for (const float s : {-1.0f, 1.0f}) { // four fins at the tail
        b.box(boxXform({0.15f * s, 0.0f, -0.27f}, {0.06f, 0.01f, 0.08f}), kRocketFin, kRocketFin);
        b.box(boxXform({0.0f, 0.15f * s, -0.27f}, {0.01f, 0.06f, 0.08f}), kRocketFin, kRocketFin);
    }
    return finish(b);
}

// Its base at y = -radius, where the sim's sphere touches the floor.
MeshData mine(float radius)
{
    MeshBuilder b;
    b.prism({{0.36f, 0.0f, 0.0f}, {0.0f, 0.14f, 0.0f}, {0.0f, 0.0f, 0.36f}, {0.0f, -radius, 0.0f}}, 16, 1.0f, 0.85f,
            1.0f, kMineBody, kMineTop, true, true);
    b.sphere(boxXform({0.0f, 0.14f - radius, 0.0f}, {0.26f, 0.12f, 0.26f}), 12, 6, kMineTop);
    b.sphere(boxXform({0.0f, 0.27f - radius, 0.0f}, {0.06f, 0.06f, 0.06f}), 8, 4, kMineLight);
    return finish(b);
}

} // namespace

MeshData buildEntityMesh(sim::EntityKind kind)
{
    const sim::EntityKindDef& def = sim::kindDef(kind);
    if (def.radius <= 0.0f) { // None, or a kind no definition has
        return {};
    }
    switch (kind) {
    case sim::EntityKind::Shell:
        return shell();
    case sim::EntityKind::FrostShot:
        return frostShot();
    case sim::EntityKind::Sentry:
        return sentry(def.radius);
    default:
        return def.cls == sim::EntityClass::Projectile ? rocket() : mine(def.radius);
    }
}

MeshData buildLootMesh()
{
    constexpr float kHalfHeight = 0.55f, kRadius = 0.4f;
    const Vec3 top{0.0f, kHalfHeight, 0.0f}, bottom{0.0f, -kHalfHeight, 0.0f};
    const std::array<Vec3, 4> ring{
        {{kRadius, 0.0f, 0.0f}, {0.0f, 0.0f, kRadius}, {-kRadius, 0.0f, 0.0f}, {0.0f, 0.0f, -kRadius}}};
    MeshBuilder b;
    for (size_t i = 0; i < ring.size(); ++i) {
        const Vec3 a = ring[i], c = ring[(i + 1) % ring.size()];
        const float light = i % 2 == 0 ? 1.1f : 0.95f; // the facets alternate, so it reads as cut
        b.tri(top, a, c, pal::shade(kCrystal, light), (top + a + c) / 3.0f);
        b.tri(bottom, a, c, pal::shade(kCrystal, 0.8f * light), (bottom + a + c) / 3.0f);
    }
    return finish(b);
}

MeshData buildSpikeRingMesh(float radius)
{
    constexpr int kSegments = 12;
    constexpr float kHalfThick = 0.05f, kSpikeLen = 0.3f, kSpikeRadius = 0.07f;
    const float halfLen = 1.05f * radius * std::tan(std::numbers::pi_v<float> / kSegments); // a little overlap
    MeshBuilder b;
    for (int i = 0; i < kSegments; ++i) {
        const float a = 2.0f * std::numbers::pi_v<float> * static_cast<float>(i) / kSegments;
        const Vec3 out{std::sin(a), 0.0f, std::cos(a)}, along{std::cos(a), 0.0f, -std::sin(a)}, up{0.0f, 1.0f, 0.0f};
        // along x up is out, and along x out is -up: both maps are right-handed.
        b.box({along * halfLen, up * kHalfThick, out * kHalfThick, out * radius}, kHoop, kHoop);
        b.prism({along * kSpikeRadius, out * kSpikeLen, up * -kSpikeRadius, out * (radius + kHalfThick)}, 6, 1.0f, 0.0f,
                1.0f, kSpike, kSpike, true, false);
    }
    return finish(b);
}

} // namespace kr::game
