// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Particles on the CPU (ADR-001 component 5, D17): bursts of round puffs and sparks that fly, slow, fall or rise,
// shrink and die. Deterministic from each burst's seed and the dt of each update, so --fixed-step frames repeat
// exactly. The renderer draws them, with the Stinger tracers and the shield rings, as one billboard batch: one draw, no
// shadow. Puffs are opaque discs (no transparency pass): they fade by shrinking. No raylib here (rule P6).
#pragma once

#include "core/Pose.hpp"
#include "core/Vec3.hpp"
#include "game/render/MeshData.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace kr::game {

struct Particle {
    core::Vec3 position, velocity; // m, m/s
    float age = 0, life = 0;       // seconds; it dies when age reaches life
    float size0 = 0, size1 = 0;    // the radius at birth and at death, m
    float drag = 0, gravity = 0;   // velocity lost per second (a fraction); m/s² downwards (negative rises)
    Rgba8 color0, color1;          // at birth and at death; alpha is how emissive (0 lit, 255 glowing)
    uint32_t seed = 0;             // the burst's, so fade() can find it
};
static_assert(sizeof(Particle) == 60); // no padding: equal systems compare equal byte for byte

// What a cue (MatchFeed's CueKind) or a wreck's trail emits. M6's eight follow Smoke.
enum class Burst : uint8_t {
    Explosion,
    MineBlast,
    Wreck,
    Pickup,
    HitSpark,
    Respawn,
    SpikeOn,
    Smoke,
    ShellBlast,
    FrostHit,
    Shatter,
    OverdriveOn,
    SentryDeploy,
    PadLaunch,
    Teleport,
    LavaSplash,
};
inline constexpr int kBursts = 16;
inline constexpr float kMaxParticleLifeSeconds = 3.0f; // no particle of any burst lives longer
[[nodiscard]] int burstSize(Burst burst);              // how many particles one emit adds; 0 for an unknown burst

class ParticleSystem {
  public:
    static constexpr size_t kMaxParticles = 2048;

    // Adds the burst's particles at `position`, drawn from `seed` alone; past kMaxParticles the rest are dropped.
    void emit(Burst burst, core::Vec3 position, uint32_t seed);
    // Ages and moves every particle by dt seconds, and removes the dead, keeping the order.
    void update(float dt);
    // The particles of every burst emitted with `seed` die within 0.2 s (a cancelled event's effect, D16).
    void fade(uint32_t seed);
    void clear();
    // Valid until the next emit, update or clear: RenderList::particles.
    [[nodiscard]] std::span<const Particle> particles() const;

  private:
    std::vector<Particle> particles_;
};

// One vertex of the billboard batch, in world space (assets/shaders/particle.vert). corner runs from -1 to 1 across a
// quad, and the fragment shader cuts away what lies outside the unit disc and shades the rest as a ball.
struct BillboardVertex {
    core::Vec3 position;
    float cornerU = 0, cornerV = 0;
    Rgba8 color; // alpha is how emissive
};
static_assert(sizeof(BillboardVertex) == 24); // uploaded as it is

// 6 vertices (two triangles) per particle: a square of its current size and colour, facing the camera, whose unit
// right and up vectors are `right` and `up`.
void appendParticles(std::vector<BillboardVertex>& out, std::span<const Particle> particles, core::Vec3 right,
                     core::Vec3 up);
// A Stinger tracer: a glowing ribbon `width` m wide from `from` to `to`, turned to face `eye`. 6 vertices.
void appendTracer(std::vector<BillboardVertex>& out, core::Vec3 from, core::Vec3 to, core::Vec3 eye, float width,
                  Rgba8 color);
// The shield (D22): a glowing ring of `radius` m, flat in the kart's own ground plane, `groundY` m below its centre
// in kart space. 6 vertices per segment, kShieldSegments of them.
inline constexpr int kShieldSegments = 24;
void appendShieldRing(std::vector<BillboardVertex>& out, const core::Pose& kart, float groundY, float radius,
                      Rgba8 color);

} // namespace kr::game
