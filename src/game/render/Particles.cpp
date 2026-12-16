// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/render/Particles.hpp"

#include "core/Rng.hpp"
#include "game/render/Palette.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace kr::game {

namespace {

using core::Vec3;

constexpr uint64_t kParticleStream = 0x5041; // core::Rng's stream for every burst; the seed picks the start
constexpr float kFadeSeconds = 0.2f;

// One kind of particle within a burst. Our own numbers, tuned by eye.
struct Part {
    uint16_t count;
    float speedMin, speedMax; // m/s
    float rise;               // added to the direction's upward part before it is normalised: > 0 biases it up
    float lifeMin, lifeMax;   // s, at most kMaxParticleLifeSeconds
    float size0, size1;       // radius, m
    float drag, gravity;      // as in Particle
    float spread;             // m: how far from the burst's centre a particle is born, along each axis
    Rgba8 color0, color1;     // alpha: how emissive
};
struct BurstDef {
    std::array<Part, 2> parts; // a part with count 0 adds nothing
};

// clang-format off
//                count speed      rise  life        size        drag grav  spread colour at birth     colour at death
constexpr std::array<BurstDef, kBursts> kBurstDefs{{
    {{{{26, 3.0f, 7.0f, 0.4f, 0.40f, 0.80f, 0.55f, 0.06f, 2.5f, -0.5f, 0.4f, {255, 224, 112, 255}, {255, 88, 28, 255}},   // Explosion: fire
       {18, 1.0f, 3.0f, 0.8f, 1.20f, 2.20f, 0.70f, 0.10f, 1.5f, -1.2f, 0.5f, {92, 88, 94, 0}, {172, 168, 174, 0}}}}},      //   and smoke
    {{{{30, 4.0f, 8.0f, 0.6f, 0.35f, 0.70f, 0.50f, 0.05f, 2.5f, 3.0f, 0.4f, {255, 236, 140, 255}, {255, 110, 30, 255}},  // MineBlast: fire
       {24, 2.0f, 5.0f, 1.0f, 0.80f, 1.60f, 0.45f, 0.08f, 1.5f, 6.0f, 0.5f, {120, 98, 72, 0}, {160, 142, 112, 0}}}}},     //   and dirt
    {{{{18, 2.0f, 5.0f, 0.8f, 0.40f, 0.90f, 0.60f, 0.06f, 2.0f, -1.0f, 0.5f, {255, 210, 96, 255}, {240, 70, 24, 255}},   // Wreck: fire
       {28, 0.8f, 2.5f, 1.2f, 1.60f, 2.60f, 0.80f, 0.12f, 1.0f, -1.5f, 0.5f, {48, 46, 52, 0}, {124, 120, 126, 0}}}}},     //   and black smoke
    {{{{24, 1.5f, 3.5f, 0.6f, 0.40f, 0.70f, 0.12f, 0.02f, 1.0f, 2.0f, 0.3f, {255, 206, 84, 255}, {255, 150, 40, 255}}}}}, // Pickup: amber sparkle
    {{{{6, 3.0f, 6.0f, 0.3f, 0.15f, 0.30f, 0.07f, 0.02f, 0.5f, 9.0f, 0.1f, {255, 240, 180, 255}, {255, 160, 60, 255}}}}},  // HitSpark
    {{{{30, 1.0f, 2.5f, 1.5f, 0.60f, 1.00f, 0.16f, 0.03f, 1.0f, -2.0f, 0.5f, {150, 235, 255, 255}, {80, 180, 255, 255}}}}}, // Respawn
    {{{{20, 3.0f, 5.0f, 0.1f, 0.30f, 0.50f, 0.09f, 0.02f, 0.5f, 6.0f, 0.3f, {230, 234, 240, 255}, {150, 156, 170, 255}}}}}, // SpikeOn
    {{{{2, 0.3f, 0.8f, 2.0f, 1.00f, 1.60f, 0.35f, 0.08f, 0.8f, -1.5f, 0.2f, {45, 43, 48, 0}, {130, 126, 130, 0}}}}},       // Smoke
    // M6's (Task 6).
    {{{{36, 4.0f, 9.0f, 0.5f, 0.45f, 0.90f, 0.65f, 0.08f, 2.5f, -0.5f, 0.5f, {255, 232, 128, 255}, {255, 96, 30, 255}},   // ShellBlast: fire
       {24, 1.5f, 4.0f, 0.9f, 1.30f, 2.40f, 0.80f, 0.12f, 1.5f, -1.0f, 0.5f, {88, 84, 92, 0}, {168, 164, 170, 0}}}}},      //   and smoke
    {{{{14, 3.0f, 6.0f, 0.4f, 0.25f, 0.50f, 0.10f, 0.02f, 1.0f, 6.0f, 0.2f, {200, 240, 255, 255}, {120, 200, 255, 255}},  // FrostHit: ice sparks
       {8, 0.5f, 1.5f, 0.6f, 0.60f, 1.00f, 0.30f, 0.06f, 2.0f, -0.5f, 0.3f, {190, 222, 245, 0}, {225, 240, 252, 0}}}}},    //   and frost mist
    {{{{30, 3.0f, 8.0f, 0.8f, 0.70f, 1.20f, 0.16f, 0.05f, 0.6f, 9.0f, 0.5f, {214, 246, 255, 160}, {130, 196, 240, 160}}, // Shatter: falling shards
       {14, 0.8f, 2.0f, 0.8f, 0.80f, 1.40f, 0.45f, 0.10f, 1.8f, -0.8f, 0.5f, {176, 214, 240, 0}, {220, 236, 250, 0}}}}},   //   and mist
    {{{{28, 2.5f, 5.0f, 0.2f, 0.30f, 0.60f, 0.16f, 0.03f, 1.5f, 1.0f, 0.5f, {255, 120, 220, 255}, {255, 210, 90, 255}},  // OverdriveOn: hot sparks
       {12, 0.5f, 1.5f, 1.2f, 0.50f, 0.90f, 0.30f, 0.05f, 1.0f, -2.0f, 0.4f, {255, 160, 240, 255}, {255, 90, 160, 255}}}}}, //   and a glow
    {{{{14, 0.8f, 2.2f, 0.3f, 0.50f, 0.90f, 0.30f, 0.10f, 2.0f, 1.0f, 0.4f, {150, 140, 120, 0}, {190, 180, 162, 0}},      // SentryDeploy: dust
       {6, 2.0f, 4.0f, 0.6f, 0.15f, 0.30f, 0.07f, 0.02f, 0.5f, 9.0f, 0.1f, {200, 255, 230, 255}, {90, 220, 200, 255}}}}},  //   and sparks
    {{{{22, 3.0f, 6.0f, 3.0f, 0.30f, 0.60f, 0.14f, 0.03f, 1.2f, 3.0f, 0.5f, {200, 255, 120, 255}, {110, 220, 60, 255}}}}}, // PadLaunch: a lift
    {{{{30, 0.6f, 2.0f, 1.5f, 0.50f, 0.90f, 0.13f, 0.02f, 1.5f, -3.0f, 0.5f, {230, 170, 255, 255}, {110, 220, 255, 255}}}}}, // Teleport
    {{{{20, 3.0f, 6.5f, 1.5f, 0.50f, 0.90f, 0.20f, 0.08f, 0.4f, 9.8f, 0.5f, {255, 200, 80, 255}, {220, 70, 20, 255}},     // LavaSplash: drops
       {10, 0.5f, 1.5f, 1.5f, 1.00f, 1.80f, 0.40f, 0.10f, 1.0f, -1.5f, 0.5f, {70, 60, 56, 0}, {150, 140, 136, 0}}}}},      //   and smoke
}};
// clang-format on

// Two triangles over the corners of a quad, counter-clockwise seen from the front.
constexpr std::array<std::array<float, 2>, 6> kCorners{{{-1, -1}, {1, -1}, {1, 1}, {-1, -1}, {1, 1}, {-1, 1}}};

} // namespace

int burstSize(Burst burst)
{
    const auto index = static_cast<size_t>(burst);
    if (index >= kBurstDefs.size()) {
        return 0;
    }
    int n = 0;
    for (const Part& part : kBurstDefs[index].parts) {
        n += part.count;
    }
    return n;
}

void ParticleSystem::emit(Burst burst, core::Vec3 position, uint32_t seed)
{
    const auto index = static_cast<size_t>(burst);
    if (index >= kBurstDefs.size()) {
        return;
    }
    core::Rng rng(seed, kParticleStream);
    const auto between = [&rng](float lo, float hi) { return lo + (hi - lo) * rng.nextFloat01(); };
    for (const Part& part : kBurstDefs[index].parts) {
        for (int i = 0; i < part.count && particles_.size() < kMaxParticles; ++i) {
            const float s = part.spread;
            Particle p;
            // Braced lists evaluate left to right, so the draws come in a fixed order.
            p.position = position + Vec3{between(-s, s), between(-s, s), between(-s, s)};
            const Vec3 dir =
                core::normalized(Vec3{between(-1.0f, 1.0f), between(0.0f, 1.0f) + part.rise, between(-1.0f, 1.0f)});
            p.velocity = dir * between(part.speedMin, part.speedMax);
            p.life = between(part.lifeMin, part.lifeMax);
            p.size0 = part.size0;
            p.size1 = part.size1;
            p.drag = part.drag;
            p.gravity = part.gravity;
            p.color0 = part.color0;
            p.color1 = part.color1;
            p.seed = seed;
            particles_.push_back(p);
        }
    }
}

void ParticleSystem::update(float dt)
{
    for (Particle& p : particles_) {
        p.age += dt;
        p.velocity *= std::max(0.0f, 1.0f - p.drag * dt);
        p.velocity.y -= p.gravity * dt;
        p.position += p.velocity * dt;
    }
    std::erase_if(particles_, [](const Particle& p) { return p.age >= p.life; });
}

void ParticleSystem::fade(uint32_t seed)
{
    for (Particle& p : particles_) {
        if (p.seed == seed) {
            p.life = std::min(p.life, p.age + kFadeSeconds);
        }
    }
}

void ParticleSystem::clear()
{
    particles_.clear();
}

std::span<const Particle> ParticleSystem::particles() const
{
    return particles_;
}

void appendParticles(std::vector<BillboardVertex>& out, std::span<const Particle> particles, core::Vec3 right,
                     core::Vec3 up)
{
    out.reserve(out.size() + kCorners.size() * particles.size());
    for (const Particle& p : particles) {
        const float t = p.life > 0.0f ? std::clamp(p.age / p.life, 0.0f, 1.0f) : 1.0f;
        const float size = p.size0 + (p.size1 - p.size0) * t;
        const Rgba8 color = pal::mix(p.color0, p.color1, t);
        for (const auto& [u, v] : kCorners) {
            out.push_back({p.position + (right * u + up * v) * size, u, v, color});
        }
    }
}

void appendTracer(std::vector<BillboardVertex>& out, core::Vec3 from, core::Vec3 to, core::Vec3 eye, float width,
                  Rgba8 color)
{
    const Vec3 side = core::normalized(core::cross(to - from, eye - from)) * (0.5f * width);
    const std::array<BillboardVertex, 4> q{{{from - side, -1.0f, 0.0f, color},
                                            {from + side, 1.0f, 0.0f, color},
                                            {to + side, 1.0f, 0.0f, color},
                                            {to - side, -1.0f, 0.0f, color}}};
    out.insert(out.end(), {q[0], q[1], q[2], q[0], q[2], q[3]});
}

void appendShieldRing(std::vector<BillboardVertex>& out, const core::Pose& kart, float groundY, float radius,
                      Rgba8 color)
{
    constexpr float kHalfWidth = 0.09f;
    // Corner (0, 0): the shader shades it flat, all glow.
    const auto at = [&](int i, float r) {
        const float a = 2.0f * std::numbers::pi_v<float> * static_cast<float>(i) / kShieldSegments;
        return BillboardVertex{core::apply(kart, {r * std::sin(a), groundY, r * std::cos(a)}), 0.0f, 0.0f, color};
    };
    for (int i = 0; i < kShieldSegments; ++i) {
        const BillboardVertex a = at(i, radius - kHalfWidth), b = at(i, radius + kHalfWidth);
        const BillboardVertex c = at(i + 1, radius + kHalfWidth), d = at(i + 1, radius - kHalfWidth);
        out.insert(out.end(), {a, b, c, a, c, d});
    }
}

} // namespace kr::game
