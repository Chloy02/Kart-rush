// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Particles and the billboard batch (Task 10, D17): bursts of a known size that all die in time, a hard cap,
// determinism from the seed, and the batch's 6 vertices per quad.
#include "game/render/Particles.hpp"

#include "core/Pose.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <vector>

using namespace kr::game;
using kr::core::Vec3;

namespace {

constexpr float kStep = 1.0f / 60.0f;
const Vec3 kAt{10.0f, 2.0f, -4.0f};

Burst burstOf(int i)
{
    return static_cast<Burst>(i);
}

bool sameBytes(std::span<const Particle> a, std::span<const Particle> b)
{
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size_bytes()) == 0;
}

} // namespace

TEST_SUITE("game/particles") {

TEST_CASE("a burst of N gives N particles, each born at age 0 within the longest life")
{
    for (int i = 0; i < kBursts; ++i) {
        CAPTURE(i);
        ParticleSystem system;
        system.emit(burstOf(i), kAt, 7);
        const int n = burstSize(burstOf(i));
        CHECK(n > 0);
        REQUIRE(system.particles().size() == static_cast<size_t>(n));
        for (const Particle& p : system.particles()) {
            CHECK(p.age == 0.0f);
            CHECK(p.life > 0.0f);
            CHECK(p.life <= kMaxParticleLifeSeconds);
            CHECK(p.seed == 7u);
            CHECK(kr::core::length(p.position - kAt) <= 1.0f);
        }
    }
    ParticleSystem system;
    system.emit(static_cast<Burst>(200), kAt, 7); // a value no burst has
    CHECK(system.particles().empty());
    CHECK(burstSize(static_cast<Burst>(200)) == 0);
}

TEST_CASE("M6's bursts look like what they are, none of them the spark it stood in for")
{
    const auto emitted = [](Burst b) {
        ParticleSystem system;
        system.emit(b, kAt, 11);
        return std::vector<Particle>(system.particles().begin(), system.particles().end());
    };
    const auto all = [](const std::vector<Particle>& ps, auto pred) { return std::ranges::all_of(ps, pred); };
    const auto any = [](const std::vector<Particle>& ps, auto pred) { return std::ranges::any_of(ps, pred); };
    const auto cold = [](const Particle& p) { return p.color0.b > p.color0.r; };
    const auto warmGlow = [](const Particle& p) { return p.color0.a == 255 && p.color0.r > p.color0.b; };
    const auto glows = [](const Particle& p) { return p.color0.a == 255; };
    const auto lit = [](const Particle& p) { return p.color0.a == 0; }; // smoke, dust or mist
    const auto falls = [](const Particle& p) { return p.gravity > 0.0f; };
    const auto rises = [](const Particle& p) { return p.gravity < 0.0f; };

    const std::vector<Particle> spark = emitted(Burst::HitSpark);
    for (int i = static_cast<int>(Burst::ShellBlast); i < kBursts; ++i) {
        CAPTURE(i);
        const std::vector<Particle> ps = emitted(burstOf(i));
        REQUIRE(!ps.empty());
        CHECK_FALSE((ps.size() == spark.size() && sameBytes(ps, spark)));
    }

    // The Boomer's shell: fire and smoke, the biggest blast there is (its splash reaches 4 m).
    const std::vector<Particle> shell = emitted(Burst::ShellBlast);
    CHECK(any(shell, warmGlow));
    CHECK(any(shell, lit));
    CHECK(burstSize(Burst::ShellBlast) > burstSize(Burst::Explosion));
    CHECK(burstSize(Burst::ShellBlast) > burstSize(Burst::MineBlast));
    // Frost: cold all through. A shatter's shards fall; a frost hit is smaller than a shatter.
    CHECK(all(emitted(Burst::FrostHit), cold));
    const std::vector<Particle> shatter = emitted(Burst::Shatter);
    CHECK(all(shatter, cold));
    CHECK(any(shatter, falls));
    CHECK(burstSize(Burst::Shatter) > burstSize(Burst::FrostHit));
    // Overdrive and the teleporter glow; the teleporter's sparkle and a pad's lift rise.
    CHECK(all(emitted(Burst::OverdriveOn), glows));
    const std::vector<Particle> teleport = emitted(Burst::Teleport);
    CHECK(all(teleport, glows));
    CHECK(all(teleport, rises));
    const std::vector<Particle> pad = emitted(Burst::PadLaunch);
    CHECK(all(pad, [](const Particle& p) { return p.velocity.y > 0.8f * kr::core::length(p.velocity); }));
    // A sentry lands in a puff of dust.
    CHECK(any(emitted(Burst::SentryDeploy), lit));
    // Lava: glowing molten drops that fall back.
    const std::vector<Particle> lava = emitted(Burst::LavaSplash);
    CHECK(any(lava, [&](const Particle& p) { return warmGlow(p) && falls(p); }));
}

TEST_CASE("every particle dies within its lifetime, and they move meanwhile")
{
    ParticleSystem system;
    for (int i = 0; i < kBursts; ++i) {
        system.emit(burstOf(i), kAt, static_cast<uint32_t>(i));
    }
    const size_t born = system.particles().size();
    system.update(kStep);
    REQUIRE(system.particles().size() == born);
    int moved = 0;
    for (const Particle& p : system.particles()) {
        CHECK(p.age == kStep);
        moved += p.position != kAt ? 1 : 0;
    }
    CHECK(moved > 0);
    const int steps = static_cast<int>(std::ceil(kMaxParticleLifeSeconds / kStep));
    for (int i = 0; i < steps; ++i) {
        system.update(kStep);
        for (const Particle& p : system.particles()) {
            REQUIRE(p.age < p.life);
            REQUIRE(std::isfinite(p.position.x + p.position.y + p.position.z));
        }
    }
    CHECK(system.particles().empty());
}

TEST_CASE("the cap holds at 2,048 particles")
{
    ParticleSystem system;
    for (uint32_t seed = 0; seed < 200; ++seed) {
        system.emit(Burst::Explosion, kAt, seed);
        REQUIRE(system.particles().size() <= ParticleSystem::kMaxParticles);
    }
    CHECK(system.particles().size() == ParticleSystem::kMaxParticles);
    system.clear();
    CHECK(system.particles().empty());
}

TEST_CASE("one seed gives the same bytes, another seed different ones")
{
    const auto run = [](uint32_t seed) {
        ParticleSystem system;
        system.emit(Burst::Wreck, kAt, seed);
        system.update(kStep);
        system.emit(Burst::HitSpark, kAt + Vec3{1.0f, 0.0f, 0.0f}, seed + 1);
        for (int i = 0; i < 30; ++i) {
            system.update(kStep);
        }
        return std::vector<Particle>(system.particles().begin(), system.particles().end());
    };
    const std::vector<Particle> a = run(42), b = run(42), c = run(43);
    REQUIRE(!a.empty());
    CHECK(sameBytes(a, b));
    CHECK_FALSE(sameBytes(a, c));
}

TEST_CASE("fade ends one seed's particles within 0.2 s and leaves the others")
{
    ParticleSystem system;
    system.emit(Burst::Wreck, kAt, 1);
    system.emit(Burst::Explosion, kAt, 2);
    const auto count = [&system](uint32_t seed) {
        size_t n = 0;
        for (const Particle& p : system.particles()) {
            n += p.seed == seed ? 1 : 0;
        }
        return n;
    };
    const size_t explosion = count(2);
    system.fade(1);
    for (int i = 0; i < 13; ++i) { // 0.2167 s
        system.update(kStep);
    }
    CHECK(count(1) == 0);
    CHECK(count(2) == explosion);
}

TEST_CASE("the batch has 6 vertices per particle, a camera-facing square of its size")
{
    ParticleSystem system;
    system.emit(Burst::Explosion, kAt, 3);
    system.update(kStep);
    const std::span<const Particle> particles = system.particles();
    std::vector<BillboardVertex> batch(5); // appended to, not replaced
    const Vec3 right{1.0f, 0.0f, 0.0f}, up{0.0f, 1.0f, 0.0f};
    appendParticles(batch, particles, right, up);
    REQUIRE(batch.size() == 5 + 6 * particles.size());
    for (size_t i = 0; i < particles.size(); ++i) {
        const Particle& p = particles[i];
        const float t = p.age / p.life;
        const float size = p.size0 + (p.size1 - p.size0) * t;
        Vec3 centre{};
        for (size_t v = 0; v < 6; ++v) {
            const BillboardVertex& vertex = batch[5 + 6 * i + v];
            REQUIRE(std::fabs(vertex.cornerU) == 1.0f);
            REQUIRE(std::fabs(vertex.cornerV) == 1.0f);
            // Each corner is the centre plus the corner's multiples of right and up, times the size.
            const Vec3 offset = (right * vertex.cornerU + up * vertex.cornerV) * size;
            const Vec3 back = vertex.position - offset;
            REQUIRE(kr::core::length(back - p.position) <= 1.0e-4f);
            centre += vertex.position;
        }
        CHECK(kr::core::length(centre / 6.0f - p.position) <= 1.0e-4f);
    }
    std::vector<BillboardVertex> none;
    appendParticles(none, {}, right, up);
    CHECK(none.empty());
}

TEST_CASE("a tracer is one ribbon from its start to its end, facing the eye")
{
    std::vector<BillboardVertex> batch;
    const Vec3 from{0.0f, 1.0f, 0.0f}, to{0.0f, 1.0f, 30.0f}, eye{5.0f, 1.0f, 15.0f};
    appendTracer(batch, from, to, eye, 0.1f, {200, 40, 40, 255});
    REQUIRE(batch.size() == 6);
    for (const BillboardVertex& v : batch) {
        CHECK(v.color.a == 255);
        CHECK(std::fabs(v.cornerU) == 1.0f);
        // Seen from the side (eye on +x), the ribbon is vertical: x stays 0, y is 1 +- 0.05.
        CHECK(std::fabs(v.position.x) <= 1.0e-5f);
        CHECK(std::fabs(std::fabs(v.position.y - 1.0f) - 0.05f) <= 1.0e-5f);
        CHECK((std::fabs(v.position.z) <= 1.0e-5f || std::fabs(v.position.z - 30.0f) <= 1.0e-5f));
    }
}

TEST_CASE("a shield ring lies flat in the kart's ground plane, round its centre")
{
    std::vector<BillboardVertex> batch;
    // A kart turned 90 degrees about Y: its ground plane is still level.
    const kr::core::Pose kart{{3.0f, 5.0f, -2.0f}, {0.0f, 0.70710677f, 0.0f, 0.70710677f}};
    appendShieldRing(batch, kart, -0.6f, 1.5f, {80, 220, 255, 255});
    REQUIRE(batch.size() == 6 * static_cast<size_t>(kShieldSegments));
    for (const BillboardVertex& v : batch) {
        CHECK(std::fabs(v.position.y - 4.4f) <= 1.0e-4f);
        const float r = std::hypot(v.position.x - 3.0f, v.position.z + 2.0f);
        CHECK(r >= 1.3f);
        CHECK(r <= 1.7f);
        CHECK(v.color.a == 255);
    }
}

} // TEST_SUITE("game/particles")
