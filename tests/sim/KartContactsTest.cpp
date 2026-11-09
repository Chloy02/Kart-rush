// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Phase 4, kart against kart (Task 12, ADR-003, S1's phaseKartVsKart): the equal-mass exchange with speed-dependent
// restitution, the scripted bump, swept separations that do not tunnel, and the order independence that makes the
// result a property of the karts and not of their seats. The arena is replaced by two sweeper doubles, so no Jolt
// world is involved.
#include "core/DetMath.hpp"
#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"
#include "core/Quat.hpp"
#include "core/Rng.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/Phases.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/world/Geometry.hpp"
#include "support/MathTestSupport.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <utility>
#include <vector>

using namespace kr::sim;
using kr::core::Quat;
using kr::core::Rng;
using kr::core::ScopedSimFpState;
using kr::core::Vec3;
using kr::test::bitsOf;
using kr::test::hasNaN;
using kr::test::nearlyEqual;
using kr::test::sameBits;

namespace {

constexpr float kHalfPiRad = 1.57079632679f;
constexpr float kRideY = 0.6f;

// The arena is open space: a kart goes where it is sent. It can report sweep overflow, to test that it is counted.
class FreeSweeper final : public ChassisSweeper {
  public:
    explicit FreeSweeper(int overflow = 0) : overflow_(overflow) {}
    [[nodiscard]] SweepResult sweep(Vec3 from, Quat, Vec3 displacement) const override
    {
        SweepResult r;
        r.position = from + displacement;
        r.hitOverflow = overflow_;
        return r;
    }

  private:
    int overflow_;
};

// A wall in the plane z = z0 facing +z: a centre that would end below it stops on it, with one contact.
class PlaneSweeper final : public ChassisSweeper {
  public:
    explicit PlaneSweeper(float z0) : z0_(z0) {}
    [[nodiscard]] SweepResult sweep(Vec3 from, Quat, Vec3 displacement) const override
    {
        SweepResult r;
        r.position = from + displacement;
        if (r.position.z < z0_) {
            r.position.z = z0_;
            r.contacts[0].normal = {0, 0, 1};
            r.contactCount = 1;
        }
        return r;
    }

  private:
    float z0_;
};

// One world of karts and the arguments of the phase. A kart that is put down stayed where it is, unless a start
// position is given: the swept test needs one.
struct Scene {
    HandlingDef h;
    WorldState w = emptyWorld(1);
    std::array<KartScratch, kMaxKarts> scratch{};
    EventBuffer events;
    StepDiagnostics diag;

    void put(int seat, Vec3 pos, float yaw, Vec3 velocity)
    {
        KartState& k = w.karts[static_cast<size_t>(seat)];
        placeKart(k, h, pos, yaw, 0.0f);
        k.velocity = velocity;
        scratch[static_cast<size_t>(seat)].startPosition = pos;
    }

    void put(int seat, Vec3 pos, float yaw, Vec3 velocity, Vec3 start)
    {
        put(seat, pos, yaw, velocity);
        scratch[static_cast<size_t>(seat)].startPosition = start;
    }

    void setCooldown(int a, int b, uint8_t ticks)
    {
        w.pairCooldown[static_cast<size_t>(a)][static_cast<size_t>(b)] = ticks;
        w.pairCooldown[static_cast<size_t>(b)][static_cast<size_t>(a)] = ticks;
    }

    void run(const ChassisSweeper& sweeper) { resolveKartContacts(h, w, scratch, sweeper, events, diag); }

    [[nodiscard]] KartState& kart(int seat) { return w.karts[static_cast<size_t>(seat)]; }
    [[nodiscard]] uint8_t cooldown(int a, int b) const
    {
        return w.pairCooldown[static_cast<size_t>(a)][static_cast<size_t>(b)];
    }
};

// Two karts nose to nose on the X axis, 1.6 m between centres (0.4 m of overlap), closing at 2 x speed.
void headOn(Scene& s, int left, int right, float speed)
{
    s.put(left, {-0.8f, kRideY, 0}, kHalfPiRad, {speed, 0, 0});
    s.put(right, {0.8f, kRideY, 0}, -kHalfPiRad, {-speed, 0, 0});
}

// The restitution of a 10 m/s closing speed, from the handling table: lerp(0.55, 0.10, (10 - 4) / 26).
float restitutionAt10(const HandlingDef& h)
{
    return kr::core::lerp(h.restitutionLow, h.restitutionHigh,
                          (10.0f - h.restitutionV0) / (h.restitutionV1 - h.restitutionV0));
}

} // namespace

TEST_SUITE("sim/kart-contacts") {
TEST_CASE("equal-mass exchange: a head-on 10 m/s closing speed changes each normal velocity by (1 + e) / 2 x 10")
{
    const ScopedSimFpState fpState;
    Scene s;
    headOn(s, 0, 1, 5.0f);
    s.setCooldown(0, 1, 5); // the bump is off: only the exchange is left
    s.run(FreeSweeper{});

    const float e = restitutionAt10(s.h);
    const float jn = 0.5f * (1.0f + e) * 10.0f;
    CHECK(nearlyEqual(jn, 7.231f, 1e-3f)); // the number the design gives, as a check on the test's own arithmetic
    // The normal is +X, from the kart on the left to the one on the right.
    CHECK(nearlyEqual(s.kart(0).velocity.x - 5.0f, -jn, 1e-3f));
    CHECK(nearlyEqual(s.kart(1).velocity.x + 5.0f, jn, 1e-3f));
    CHECK(nearlyEqual(s.kart(0).velocity.y, 0.0f, 1e-6f));
    CHECK(nearlyEqual(s.kart(0).velocity.z, 0.0f, 1e-4f));
    // The cooldown ran: no bump, no event, no flag, and the cooldown itself is left for the step's timers.
    CHECK(s.events.count == 0);
    CHECK(s.diag.bumps == 0);
    CHECK(s.diag.kartContacts == 1);
    CHECK((s.kart(0).flags & kBumped) == 0);
    CHECK(s.cooldown(0, 1) == 5);
    CHECK(s.cooldown(1, 0) == 5);
}

TEST_CASE("equal-mass exchange: karts that are already separating exchange nothing")
{
    const ScopedSimFpState fpState;
    Scene s;
    headOn(s, 0, 1, -5.0f); // overlapping, but moving apart
    s.run(FreeSweeper{});
    CHECK(nearlyEqual(s.kart(0).velocity.x, -5.0f, 1e-6f));
    CHECK(nearlyEqual(s.kart(1).velocity.x, 5.0f, 1e-6f));
    CHECK(s.events.count == 0);
    CHECK(s.cooldown(0, 1) == 0);
    // They are still pushed apart: the positions are corrected whatever the velocities do.
    CHECK(s.kart(0).position.x < -0.8f);
    CHECK(s.kart(1).position.x > 0.8f);
}

TEST_CASE("scripted bump: with the cooldown at 0 each kart also gets half the kick, and the pair is on cooldown")
{
    const ScopedSimFpState fpState;
    Scene s;
    headOn(s, 0, 1, 5.0f);
    s.run(FreeSweeper{});

    const float e = restitutionAt10(s.h);
    const float jn = 0.5f * (1.0f + e) * 10.0f;
    const float kick = 0.5f * std::min(5.0f, 2.0f + 0.10f * 10.0f); // 1.5 m/s each
    CHECK(nearlyEqual(kick, 1.5f, 1e-6f));
    CHECK(nearlyEqual(s.kart(0).velocity.x, 5.0f - jn - kick, 1e-3f));
    CHECK(nearlyEqual(s.kart(1).velocity.x, -5.0f + jn + kick, 1e-3f));
    CHECK(s.cooldown(0, 1) == 15);
    CHECK(s.cooldown(1, 0) == 15);
    CHECK(s.diag.bumps == 1);
    CHECK((s.kart(0).flags & kBumped) != 0);
    CHECK((s.kart(1).flags & kBumped) != 0);
    REQUIRE(s.events.count == 1);
    const SimEvent& ev = s.events.items[0];
    CHECK(ev.kind == EventKind::KartBump);
    CHECK(ev.seatA == 0);
    CHECK(ev.seatB == 1);
    CHECK(ev.tick == s.w.tick);
    CHECK(ev.entity == 0);
}

TEST_CASE("scripted bump: the event names the lower seat first, whichever kart is on the left")
{
    const ScopedSimFpState fpState;
    Scene s;
    headOn(s, 3, 1, 5.0f); // seat 3 on the left: the pair is oriented 3 -> 1 by position
    s.run(FreeSweeper{});
    REQUIRE(s.events.count == 1);
    CHECK(s.events.items[0].seatA == 1);
    CHECK(s.events.items[0].seatB == 3);
    CHECK(s.cooldown(1, 3) == 15);
    CHECK(s.cooldown(3, 1) == 15);
    // The left kart, seat 3, is thrown back: the response follows the positions, not the seats.
    CHECK(s.kart(3).velocity.x < 0.0f);
    CHECK(s.kart(1).velocity.x > 0.0f);
}

TEST_CASE("scripted bump: a bump closes at more than 1.5 m/s, and a bigger closing speed kicks harder, up to 5 m/s")
{
    const ScopedSimFpState fpState;
    {
        Scene gentle;
        headOn(gentle, 0, 1, 0.7f); // closing 1.4 m/s: an exchange, no bump
        gentle.run(FreeSweeper{});
        CHECK(gentle.diag.bumps == 0);
        CHECK(gentle.events.count == 0);
        CHECK(gentle.diag.kartContacts == 1);
        CHECK(gentle.kart(0).velocity.x < 0.7f); // the exchange did act
    }
    {
        Scene hard;
        headOn(hard, 0, 1, 20.0f); // closing 40 m/s: the kick is capped at 5 m/s, 2.5 each, and e is 0.10
        hard.run(FreeSweeper{});
        const float jn = 0.5f * (1.0f + 0.10f) * 40.0f;
        CHECK(nearlyEqual(hard.kart(0).velocity.x, 20.0f - jn - 2.5f, 1e-3f));
        CHECK(nearlyEqual(hard.kart(1).velocity.x, -20.0f + jn + 2.5f, 1e-3f));
    }
}

TEST_CASE("response: a contact normal tilted by a height difference still pushes along the ground, never up")
{
    const ScopedSimFpState fpState;
    Scene s;
    // Nose to nose as before, but the right kart's centre is 0.3 m higher: the closest points are the two inner ends,
    // so the normal is (0.86, 0.51, 0). The bump and the exchange act on its horizontal part, along +X.
    s.put(0, {-0.8f, kRideY, 0}, kHalfPiRad, {5, 0, 0});
    s.put(1, {0.8f, kRideY + 0.3f, 0}, -kHalfPiRad, {-5, 0, 0});
    s.run(FreeSweeper{});
    const float e = restitutionAt10(s.h);
    CHECK(s.diag.kartContacts == 1);
    CHECK(s.kart(0).velocity.y == 0.0f);
    CHECK(s.kart(1).velocity.y == 0.0f);
    CHECK(nearlyEqual(s.kart(0).velocity.x, 5.0f - 0.5f * (1.0f + e) * 10.0f - 1.5f, 1e-3f));
    CHECK(nearlyEqual(s.kart(1).velocity.x, -5.0f + 0.5f * (1.0f + e) * 10.0f + 1.5f, 1e-3f));
    // The separation, which is a position and not a velocity, does use the whole normal: the right kart is lifted.
    CHECK(s.kart(1).position.y > kRideY + 0.3f);
    CHECK(s.kart(0).position.y < kRideY);
}

TEST_CASE("response: one kart on top of another has a vertical normal, which the exchange uses as it is")
{
    const ScopedSimFpState fpState;
    Scene s;
    // Stacked with 0.5 m between the axes (0.4 m of overlap), the upper one falling at 3 m/s onto the lower one at
    // rest.
    s.put(0, {0, kRideY, 0}, 0.0f, {0, 0, 0});
    s.put(1, {0, kRideY + 0.5f, 0}, 0.0f, {0, -3, 0});
    s.run(FreeSweeper{});
    for (const int seat : {0, 1}) {
        CHECK_FALSE(hasNaN(s.kart(seat).velocity));
        CHECK_FALSE(hasNaN(s.kart(seat).position));
    }
    // e = 0.55 at 3 m/s: the exchange is 0.5 x 1.55 x 3 = 2.325 m/s, and the bump adds half of 2 + 0.1 x 3 each way.
    CHECK(nearlyEqual(s.kart(1).velocity.y, -3.0f + 2.325f + 1.15f, 1e-3f));
    CHECK(nearlyEqual(s.kart(0).velocity.y, -2.325f - 1.15f, 1e-3f));
    CHECK(s.kart(0).velocity.x == 0.0f);
    CHECK(s.kart(1).velocity.z == 0.0f);
    CHECK(nearlyEqual(s.kart(0).position.y, kRideY - 0.199f, 1e-4f));
    CHECK(nearlyEqual(s.kart(1).position.y, kRideY + 0.5f + 0.199f, 1e-4f));
}

TEST_CASE("response: a normal with a horizontal part of 0.14 is used as it is, one of 0.45 acts along the ground")
{
    const ScopedSimFpState fpState;
    // Axes parallel along z, so the normal is the offset between them. The upper kart is at (dx, dy) from the lower
    // one, falling at 3 m/s and coming in at 4 m/s from the right.
    const auto run = [](float dx, float dy) {
        Scene s;
        s.put(0, {0, kRideY, 0}, 0.0f, {0, 0, 0});
        s.put(1, {dx, kRideY + dy, 0}, 0.0f, {-4, -3, 0});
        s.run(FreeSweeper{});
        return s;
    };
    {
        // 0.1 m across and 0.7 m up: the normal is (0.14, 0.99, 0). Its horizontal part is under 0.3, so it is used
        // whole and the upper kart is thrown up: the exchange and the kick are about 3.9 m/s, almost all of it
        // vertical.
        Scene s = run(0.1f, 0.7f);
        CHECK(s.diag.kartContacts == 1);
        CHECK(s.kart(1).velocity.y > -1.0f);
        CHECK(s.kart(0).velocity.y < -3.5f);
    }
    {
        // 0.3 m across and 0.6 m up: the normal is (0.45, 0.89, 0). Its horizontal part is over 0.3, so only that part
        // is used, along +X: nothing is thrown up or down, and the closing speed is the 4 m/s along x.
        Scene s = run(0.3f, 0.6f);
        CHECK(s.diag.kartContacts == 1);
        CHECK(s.kart(1).velocity.y == -3.0f);
        CHECK(s.kart(0).velocity.y == 0.0f);
        CHECK(s.kart(1).velocity.x > -4.0f + 3.0f);
        CHECK(s.kart(0).velocity.x < -3.0f);
    }
}

TEST_CASE("positions: a head-on overlap is separated by Jacobi to the slop, along the normal")
{
    const ScopedSimFpState fpState;
    Scene s;
    headOn(s, 0, 1, 5.0f);
    s.run(FreeSweeper{});
    // 0.4 m of overlap, 0.002 m of slop kept: 0.199 m each.
    CHECK(nearlyEqual(s.kart(0).position.x, -0.8f - 0.199f, 1e-4f));
    CHECK(nearlyEqual(s.kart(1).position.x, 0.8f + 0.199f, 1e-4f));
    CHECK(nearlyEqual(s.kart(0).position.y, kRideY, 1e-5f));
    CHECK(nearlyEqual(s.kart(0).position.z, 0.0f, 1e-4f));
    CHECK(nearlyEqual(s.diag.maxPairPenetrationAfter, 0.002f, 1e-4f));
}

TEST_CASE("positions: an overlap within the 0.002 m slop is left alone, and one just above it is corrected to the slop")
{
    const ScopedSimFpState fpState;
    {
        Scene s;
        // Nose to nose at rest, 1.9985 m between centres: 0.0015 m of overlap, which is contact but within the slop.
        s.put(0, {-0.99925f, kRideY, 0}, kHalfPiRad, {0, 0, 0});
        s.put(1, {0.99925f, kRideY, 0}, -kHalfPiRad, {0, 0, 0});
        const WorldState before = s.w;
        s.run(FreeSweeper{});
        CHECK(s.diag.kartContacts == 1);
        CHECK(std::memcmp(&before.karts, &s.w.karts, sizeof(before.karts)) == 0);
    }
    {
        Scene s;
        // 0.01 m of overlap: corrected by 0.008 m in all, 0.004 m each.
        s.put(0, {-0.995f, kRideY, 0}, kHalfPiRad, {0, 0, 0});
        s.put(1, {0.995f, kRideY, 0}, -kHalfPiRad, {0, 0, 0});
        s.run(FreeSweeper{});
        CHECK(nearlyEqual(s.kart(0).position.x, -0.999f, 2e-5f));
        CHECK(nearlyEqual(s.kart(1).position.x, 0.999f, 2e-5f));
    }
}

TEST_CASE("no tunnelling at speed: capsules 1 m apart closing at 80 m/s end separated, on their own sides")
{
    const ScopedSimFpState fpState;
    Scene s;
    // Side by side along X, yaw 0 (axes along Z), 1 m between centres: 0.1 m clear. Each moves 40 m/s = 0.667 m in the
    // tick and they pass through each other: at the tick's end the centres are 0.333 m apart, on the wrong sides.
    const float step = 40.0f * kDt;
    s.put(0, {-0.5f + step, kRideY, 0}, 0.0f, {40, 0, 0}, {-0.5f, kRideY, 0});
    s.put(1, {0.5f - step, kRideY, 0}, 0.0f, {-40, 0, 0}, {0.5f, kRideY, 0});
    s.run(FreeSweeper{});

    CHECK(s.diag.tunnelFixes == 1);
    CHECK(s.diag.kartContacts == 1);
    // Back on their own sides along the approach axis (X), and apart.
    CHECK(s.kart(0).position.x < s.kart(1).position.x);
    CHECK(nearlyEqual(s.kart(0).position.x, -0.449f, 2e-3f));
    CHECK(nearlyEqual(s.kart(1).position.x, 0.449f, 2e-3f));
    // The normal was the approach axis: nothing moved sideways or up.
    CHECK(nearlyEqual(s.kart(0).position.z, 0.0f, 1e-3f));
    CHECK(nearlyEqual(s.kart(1).position.z, 0.0f, 1e-3f));
    CHECK(nearlyEqual(s.kart(0).position.y, kRideY, 1e-3f));
    CHECK(nearlyEqual(s.kart(1).position.y, kRideY, 1e-3f));
    CHECK(kartPairPenetration(s.h, s.kart(0), s.kart(1)) <= 0.02f);
    CHECK(s.diag.maxPairPenetrationAfter <= 0.02f);
    // The exchange saw a closing speed of 80 m/s along that axis: e is 0.10 there, and the kick 5 m/s.
    const float jn = 0.5f * (1.0f + 0.10f) * 80.0f;
    CHECK(nearlyEqual(s.kart(0).velocity.x, 40.0f - jn - 2.5f, 1e-2f));
    CHECK(nearlyEqual(s.kart(1).velocity.x, -40.0f + jn + 2.5f, 1e-2f));
    CHECK(s.events.count == 1);
}

TEST_CASE("no tunnelling: the swept depth alone, with one Jacobi pass, already puts the pair back on its own sides")
{
    const ScopedSimFpState fpState;
    Scene s;
    s.h.jacobiIterations = 1; // no later pass, with a better normal, to finish the job: the first correction must do it
    const float step = 40.0f * kDt;
    s.put(0, {-0.5f + step, kRideY, 0}, 0.0f, {40, 0, 0}, {-0.5f, kRideY, 0});
    s.put(1, {0.5f - step, kRideY, 0}, 0.0f, {-40, 0, 0}, {0.5f, kRideY, 0});
    s.run(FreeSweeper{});
    CHECK(s.diag.tunnelFixes == 1);
    // The separating-axis depth of the end-of-tick capsules along the approach axis is 1.233 m, so each kart moves
    // (1.233 - 0.002) / 2 = 0.6155 m back to where it came from.
    CHECK(nearlyEqual(s.kart(0).position.x, -0.449f, 2e-3f));
    CHECK(nearlyEqual(s.kart(1).position.x, 0.449f, 2e-3f));
}

TEST_CASE("no tunnelling: a slow pair already in contact is not a swept pair")
{
    const ScopedSimFpState fpState;
    Scene s;
    headOn(s, 0, 1, 5.0f);
    CHECK(s.diag.tunnelFixes == 0);
    s.run(FreeSweeper{});
    CHECK(s.diag.tunnelFixes == 0);
}

TEST_CASE("no tunnelling: a fast pair that was already touching at the start of the tick is not swept")
{
    const ScopedSimFpState fpState;
    Scene s;
    // Overlapping by 0.2 m at the start and by 0.8 m at the end, after closing 0.6 m in the tick (36 m/s): a persistent
    // contact, whose end-of-tick closest points are reliable, so the sub-stepping is not used.
    s.put(0, {-0.6f, kRideY, 0}, kHalfPiRad, {18, 0, 0}, {-0.9f, kRideY, 0});
    s.put(1, {0.6f, kRideY, 0}, -kHalfPiRad, {-18, 0, 0}, {0.9f, kRideY, 0});
    s.run(FreeSweeper{});
    CHECK(s.diag.tunnelFixes == 0);
    CHECK(s.diag.kartContacts == 1);
    CHECK(s.kart(0).position.x < s.kart(1).position.x);
    CHECK(nearlyEqual(s.kart(0).position.x, -0.999f, 2e-3f));
    CHECK(nearlyEqual(s.kart(1).position.x, 0.999f, 2e-3f));
}

TEST_CASE("order independence: eight karts overlapping in a tight ring give the same bits whichever seats they sit in")
{
    const ScopedSimFpState fpState;
    struct Ring {
        std::array<Vec3, kMaxKarts> pos, vel;
        std::array<float, kMaxKarts> yaw;
    } ring;
    for (size_t i = 0; i < kMaxKarts; ++i) {
        float s = 0.0f;
        float c = 0.0f;
        kr::core::det::sinCos(static_cast<float>(i) * (kr::core::kPi / 4.0f), s, c);
        // Centres about 2 m across, not quite a circle (so that no pair is symmetric): 18 of the 28 pairs touch. At 3 m
        // across only the 8 neighbouring pairs do, which is a gentler test.
        const float radius = 1.0f - 0.04f * static_cast<float>(i % 3);
        ring.pos[i] = {radius * c, kRideY + 0.003f * static_cast<float>(i), radius * s};
        // Inward at 6 to 20 m/s: the opposite karts close fast enough to be swept pairs.
        const float speed = 6.0f + 2.0f * static_cast<float>(i);
        ring.vel[i] = {-c * speed, 0.0f, -s * speed};
        ring.yaw[i] = static_cast<float>(i) * 0.9f + 0.3f; // all different headings
    }

    // Identity i sits in seat perm[i]; the returned world is indexed by seat.
    struct Outcome {
        Scene scene;
        std::vector<std::pair<int, int>> bumps; // by identity, lower first
    };
    const auto run = [&](const std::array<int, kMaxKarts>& perm) {
        Outcome o;
        std::array<int, kMaxKarts> identityOf{};
        for (size_t i = 0; i < kMaxKarts; ++i) {
            const size_t seat = static_cast<size_t>(perm[i]);
            identityOf[seat] = static_cast<int>(i);
            o.scene.put(perm[i], ring.pos[i], ring.yaw[i], ring.vel[i], ring.pos[i] - ring.vel[i] * kDt);
        }
        o.scene.run(FreeSweeper{});
        for (const SimEvent& ev : o.scene.events.view()) {
            const int a = identityOf[ev.seatA];
            const int b = identityOf[ev.seatB];
            o.bumps.emplace_back(std::min(a, b), std::max(a, b));
        }
        std::ranges::sort(o.bumps);
        return o;
    };

    const std::array<int, kMaxKarts> identity{0, 1, 2, 3, 4, 5, 6, 7};
    const Outcome reference = run(identity);
    // The scene must be a real test: many pairs in contact, bumps, and swept pairs among them. The Jacobi passes do not
    // settle it in four, so the later passes matter too.
    REQUIRE(reference.scene.diag.kartContacts >= 12);
    REQUIRE(reference.scene.diag.bumps >= 8);
    REQUIRE(reference.scene.diag.tunnelFixes >= 2);
    REQUIRE(reference.scene.diag.maxPairPenetrationAfter > 0.01f);
    REQUIRE(reference.scene.events.dropped == 0);

    const std::array<std::array<int, kMaxKarts>, 4> perms{
        {{5, 2, 7, 0, 3, 6, 1, 4}, {7, 6, 5, 4, 3, 2, 1, 0}, {1, 2, 3, 4, 5, 6, 7, 0}, {3, 0, 6, 1, 7, 4, 2, 5}}};
    for (const auto& perm : perms) {
        const Outcome shuffled = run(perm);
        for (size_t i = 0; i < kMaxKarts; ++i) {
            const KartState& a = reference.scene.w.karts[i];
            const KartState& b = shuffled.scene.w.karts[static_cast<size_t>(perm[i])];
            CHECK_MESSAGE(std::memcmp(&a, &b, sizeof(KartState)) == 0, "kart identity " << i << " in seat " << perm[i]);
            CHECK_FALSE(hasNaN(b.position));
            for (size_t j = 0; j < kMaxKarts; ++j) {
                CHECK(reference.scene.w.pairCooldown[i][j] ==
                      shuffled.scene.w.pairCooldown[static_cast<size_t>(perm[i])][static_cast<size_t>(perm[j])]);
            }
        }
        CHECK(shuffled.bumps == reference.bumps);
        CHECK(shuffled.scene.diag.kartContacts == reference.scene.diag.kartContacts);
        CHECK(shuffled.scene.diag.bumps == reference.scene.diag.bumps);
        CHECK(shuffled.scene.diag.tunnelFixes == reference.scene.diag.tunnelFixes);
        CHECK(bitsOf(shuffled.scene.diag.maxPairPenetrationAfter) ==
              bitsOf(reference.scene.diag.maxPairPenetrationAfter));
    }
}

TEST_CASE("order independence: the penetration diagnostic is the same bits with the two seats swapped")
{
    const ScopedSimFpState fpState;
    // Parallel, antiparallel and perpendicular axes are where the closest points are exact up to which kart is first,
    // so only the orientation keeps the last bit of the figure from depending on the seats. Every pair overlaps (the
    // axes are at most 0.87 m apart, the radii sum to 0.9) and is left at the slop, so the figure is about 0.002 m.
    constexpr int kScenes = 600;
    const std::array<float, 3> turns{0.0f, kr::core::kPi, kHalfPiRad};
    Rng rng(0x7061'7261ULL, 1);
    int inContact = 0;
    for (int i = 0; i < kScenes; ++i) {
        const float yaw = rng.nextFloat01() * kr::core::kTwoPi;
        const float turn = turns[static_cast<size_t>(i) % turns.size()];
        const Vec3 a{(rng.nextFloat01() - 0.5f) * 40.0f, kRideY, (rng.nextFloat01() - 0.5f) * 40.0f};
        const Vec3 b =
            a + Vec3{(rng.nextFloat01() - 0.5f) * 1.2f, 0.2f * rng.nextFloat01(), (rng.nextFloat01() - 0.5f) * 1.2f};
        const Vec3 va{(rng.nextFloat01() - 0.5f) * 8.0f, 0.0f, (rng.nextFloat01() - 0.5f) * 8.0f};
        const Vec3 vb{(rng.nextFloat01() - 0.5f) * 8.0f, 0.0f, (rng.nextFloat01() - 0.5f) * 8.0f};

        Scene lowFirst, highFirst; // the kart at `a` in seat 0 or in seat 1
        lowFirst.put(0, a, yaw, va);
        lowFirst.put(1, b, yaw + turn, vb);
        highFirst.put(1, a, yaw, va);
        highFirst.put(0, b, yaw + turn, vb);
        lowFirst.run(FreeSweeper{});
        highFirst.run(FreeSweeper{});

        inContact += lowFirst.diag.kartContacts;
        INFO("scene " << i << ": " << lowFirst.diag.maxPairPenetrationAfter << " against "
                      << highFirst.diag.maxPairPenetrationAfter);
        CHECK(bitsOf(lowFirst.diag.maxPairPenetrationAfter) == bitsOf(highFirst.diag.maxPairPenetrationAfter));
        CHECK(std::memcmp(&lowFirst.kart(0), &highFirst.kart(1), sizeof(KartState)) == 0);
        CHECK(std::memcmp(&lowFirst.kart(1), &highFirst.kart(0), sizeof(KartState)) == 0);
    }
    CHECK(inContact == kScenes);
}

TEST_CASE("a blocked kart takes no separation: the one pushing it takes all of it, less the slop")
{
    const ScopedSimFpState fpState;
    Scene s;
    constexpr float kWallZ = 5.0f;
    // The target's centre is on the wall; the pusher is 1.7 m ahead of it nose to tail, which is 0.6 m between the
    // axes, an overlap of 0.3 m.
    s.put(0, {0, kRideY, kWallZ}, 0.0f, {0, 0, -3});
    s.put(1, {0, kRideY, kWallZ + 1.7f}, 0.0f, {0, 0, 0});
    const float targetZ = s.kart(0).position.z;
    s.run(PlaneSweeper{kWallZ});

    CHECK(bitsOf(s.kart(0).position.z) == bitsOf(targetZ));
    // Half of 0.298 m on the first pass, and the whole remaining overlap once the wall has blocked the target:
    // 0.3 - 0.002 m in all.
    CHECK(nearlyEqual(s.kart(1).position.z, kWallZ + 1.7f + 0.298f, 1e-4f));
    CHECK(nearlyEqual(s.diag.maxPairPenetrationAfter, 0.002f, 1e-4f));
    // The wall's contact went through the arena response: the velocity into it is gone, and the wall flag is set.
    CHECK(s.kart(0).velocity.z == 0.0f);
    CHECK((s.kart(0).flags & kWallContact) != 0);
    CHECK((s.kart(1).flags & kWallContact) == 0);
}

TEST_CASE("a blocked kart: without a wall the same overlap is shared equally")
{
    const ScopedSimFpState fpState;
    Scene s;
    s.put(0, {0, kRideY, 5.0f}, 0.0f, {0, 0, 0});
    s.put(1, {0, kRideY, 5.0f + 1.7f}, 0.0f, {0, 0, 0});
    s.run(FreeSweeper{});
    CHECK(nearlyEqual(s.kart(0).position.z, 5.0f - 0.149f, 1e-4f));
    CHECK(nearlyEqual(s.kart(1).position.z, 6.7f + 0.149f, 1e-4f));
}

TEST_CASE("coincident karts at one position separate along +X, the lower seat on the -X side, without a NaN")
{
    const ScopedSimFpState fpState;
    Scene s;
    // Both placed at one spawn: bitwise the same pose, and nothing to orient the pair by but the seat (the last
    // tie-break of the orientation). Axes along Z, so that +X is exactly across them.
    s.put(5, {2.0f, kRideY, -3.0f}, 0.0f, {0, 0, 0});
    s.put(2, {2.0f, kRideY, -3.0f}, 0.0f, {0, 0, 0});
    REQUIRE(sameBits(s.kart(2).position, s.kart(5).position));
    s.run(FreeSweeper{});

    for (const int seat : {2, 5}) {
        CHECK_FALSE(hasNaN(s.kart(seat).position));
        CHECK_FALSE(hasNaN(s.kart(seat).velocity));
        CHECK(bitsOf(s.kart(seat).position.y) == bitsOf(kRideY));
        CHECK(bitsOf(s.kart(seat).position.z) == bitsOf(-3.0f));
    }
    // The full 0.9 m of overlap, less the slop: 0.449 m each, along X.
    CHECK(nearlyEqual(s.kart(2).position.x, 2.0f - 0.449f, 1e-4f));
    CHECK(nearlyEqual(s.kart(5).position.x, 2.0f + 0.449f, 1e-4f));
    CHECK(s.diag.kartContacts == 1);
    CHECK(s.diag.bumps == 0); // at rest: nothing closes
    CHECK(s.diag.maxPairPenetrationAfter <= 0.003f);
}

TEST_CASE("coincident karts at an angle to X are still ordered by seat along X, and end apart")
{
    const ScopedSimFpState fpState;
    for (const float yaw : {0.7f, -2.5f, 1.0f}) {
        Scene s;
        s.put(6, {2.0f, kRideY, -3.0f}, yaw, {0, 0, 0});
        s.put(1, {2.0f, kRideY, -3.0f}, yaw, {0, 0, 0});
        s.run(FreeSweeper{});
        // The first pass is along +X whatever the heading; the later passes use the true normal between the capsules,
        // which is not X, so only the order and the separation are fixed.
        CHECK_FALSE(hasNaN(s.kart(1).position));
        CHECK_FALSE(hasNaN(s.kart(6).position));
        CHECK(s.kart(1).position.x < s.kart(6).position.x);
        CHECK(s.diag.maxPairPenetrationAfter <= 0.003f); // the four passes settle it to the slop
    }
}

TEST_CASE("coincident karts: three at one position are ordered by seat along +X, the same every time")
{
    const ScopedSimFpState fpState;
    Scene s;
    for (const int seat : {6, 1, 4}) {
        s.put(seat, {-1.0f, kRideY, 4.0f}, -0.4f, {0, 0, 0});
    }
    s.run(FreeSweeper{});
    for (const int seat : {1, 4, 6}) {
        CHECK_FALSE(hasNaN(s.kart(seat).position));
    }
    CHECK(s.kart(1).position.x < s.kart(4).position.x);
    CHECK(s.kart(4).position.x < s.kart(6).position.x);
    CHECK(s.diag.kartContacts == 3);
    // Seat 4's neighbours push it both ways at once: its corrections cancel and it stays where it began.
    CHECK(nearlyEqual(s.kart(4).position.x, -1.0f, 1e-5f));
}

TEST_CASE("coincident karts at bitwise-equal positions but crossed headings still separate along +X")
{
    const ScopedSimFpState fpState;
    Scene s;
    s.put(0, {0, kRideY, 0}, 0.0f, {0, 0, 0});
    s.put(1, {0, kRideY, 0}, kHalfPiRad, {0, 0, 0}); // a cross: the axes meet at both centres
    s.run(FreeSweeper{});
    CHECK_FALSE(hasNaN(s.kart(0).position));
    CHECK_FALSE(hasNaN(s.kart(1).position));
    CHECK(s.kart(0).position.x < 0.0f);
    CHECK(s.kart(1).position.x > 0.0f);
    CHECK(nearlyEqual(s.kart(0).position.z, 0.0f, 1e-6f));
}

TEST_CASE("karts that are not live take no part: an empty slot, a wreck and a kart that is far away change nothing")
{
    const ScopedSimFpState fpState;
    Scene s;
    s.put(0, {0, kRideY, 0}, 0.0f, {0, 0, 0});
    s.put(3, {0, kRideY, 0}, 0.0f, {0, 0, 0});
    s.kart(3).life = LifeState::Wrecked;
    s.put(6, {40, kRideY, 0}, 0.0f, {0, 0, 0});
    // Seats 1, 2, 4, 5 and 7 stay cleared: all-zero bytes, a zero quaternion included.
    const WorldState before = s.w;
    s.run(FreeSweeper{});
    CHECK(std::memcmp(&before, &s.w, sizeof(WorldState)) == 0);
    CHECK(s.diag.kartContacts == 0);
    CHECK(s.events.count == 0);
    CHECK(s.diag.maxPairPenetrationAfter == 0.0f);
}

TEST_CASE("diagnostics: sweep overflow is summed, and maxPairPenetrationAfter is what is left after the Jacobi passes")
{
    const ScopedSimFpState fpState;
    Scene s;
    headOn(s, 0, 1, 5.0f);
    s.diag.maxPairPenetrationAfter = 9.0f; // the phase sets it: nothing of an earlier step survives
    s.run(FreeSweeper{4});
    // One separating pass moves each kart once, and each sweep reports 4 hits over the cap. A last pass for the
    // rounding dust above the slop may add two more sweeps, so the count is a multiple of 4, not exactly 8.
    CHECK(s.diag.hitOverflow >= 8);
    CHECK(s.diag.hitOverflow % 4 == 0);
    CHECK(s.diag.maxPairPenetrationAfter < 0.01f);
    CHECK(s.diag.kartContacts == 1);
}

TEST_CASE("a kart in no contact is left exactly as it was")
{
    const ScopedSimFpState fpState;
    Scene s;
    s.put(0, {0, kRideY, 0}, 0.3f, {7, 0, 1});
    s.put(1, {10, kRideY, 0}, -1.0f, {-7, 0, 2});
    const WorldState before = s.w;
    s.run(FreeSweeper{});
    CHECK(std::memcmp(&before, &s.w, sizeof(WorldState)) == 0);
    CHECK(s.diag.kartContacts == 0);
}
} // TEST_SUITE("sim/kart-contacts")
