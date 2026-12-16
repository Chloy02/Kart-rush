// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Error smoothing (Task 9, finding 15): the rendered position stays put when prediction is corrected, then the offset
// decays; ADR-004's snap and ignore distances; the visible-jump counter.
#include "net/client/ErrorSmoother.hpp"

#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/SimTypes.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <doctest/doctest.h>

using namespace kr::net;
using kr::core::length;
using kr::core::Vec3;

namespace {

// How far the rendered position is from the sim's: the offset's length.
float offsetOf(const ErrorSmoother& s, uint8_t seat, Vec3 sim)
{
    return length(s.renderPosition(seat, sim) - sim);
}

constexpr double kDegree = 3.14159265358979323846 / 180.0;

// A turn of `degrees` about +Y.
kr::core::Quat yawDeg(double degrees)
{
    const double half = degrees * kDegree / 2.0;
    return {0.0f, static_cast<float>(std::sin(half)), 0.0f, static_cast<float>(std::cos(half))};
}

// The angle between two rotations, in degrees (q and -q are one rotation). Tests may use trigonometry; the smoother
// does not.
double degreesBetween(kr::core::Quat a, kr::core::Quat b)
{
    // conjugate(a) * b in double, and its angle from atan2, which stays precise for small angles where acos does not.
    const double ax = -a.x, ay = -a.y, az = -a.z, aw = a.w;
    const double bx = b.x, by = b.y, bz = b.z, bw = b.w;
    const double x = aw * bx + ax * bw + ay * bz - az * by;
    const double y = aw * by - ax * bz + ay * bw + az * bx;
    const double z = aw * bz + ax * by - ay * bx + az * bw;
    const double w = aw * bw - ax * bx - ay * by - az * bz;
    return 2.0 * std::atan2(std::sqrt(x * x + y * y + z * z), std::fabs(w)) / kDegree;
}

bool same(kr::core::Quat a, kr::core::Quat b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w;
}

} // namespace

TEST_SUITE("net/smoothing") {
TEST_CASE("a 1 m correction leaves the rendered position still and then decays by 0.9 per tick")
{
    ErrorSmoother s;
    // Small coordinates keep float rounding well under the 1e-5 m the decay is checked to.
    const Vec3 before{0.5f, 0.0f, 0.25f};
    const Vec3 after{1.5f, 0.0f, 0.25f}; // the sim moved 1 m, so the offset is -1 m along x

    s.onCorrection(2, before, after);
    CHECK(s.renderPosition(2, after) == before);
    CHECK(s.visibleJumps(2) == 0);

    double expected = 1.0;
    for (int tick = 1; tick <= 22; ++tick) {
        s.advanceTick();
        expected *= 0.9;
        CHECK(std::fabs(static_cast<double>(offsetOf(s, 2, after)) - expected) < 1e-5);
        if (tick == 7) {
            CHECK(std::fabs(static_cast<double>(offsetOf(s, 2, after)) - 0.4782969) < 1e-5);
        }
    }
    CHECK(offsetOf(s, 2, after) < 0.1f);
    CHECK(s.visibleJumps(2) == 0);
}

TEST_CASE("a second correction during an active offset does not double-count it")
{
    ErrorSmoother s;
    // The first correction leaves an offset of 0.5 m along +x: simBefore - simAfter = +0.5.
    s.onCorrection(0, {1.5f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    CHECK(offsetOf(s, 0, {1.0f, 0.0f, 0.0f}) == doctest::Approx(0.5f).epsilon(1e-6));

    // The sim now says 0.3 m less than it did. The rendered position (1.5) must not move, so the offset is 0.8 m, not
    // 0.5 + 0.3 counted twice or 1.3.
    const Vec3 shownBefore = s.renderPosition(0, {1.0f, 0.0f, 0.0f});
    s.onCorrection(0, {1.0f, 0.0f, 0.0f}, {0.7f, 0.0f, 0.0f});
    const Vec3 shownAfter = s.renderPosition(0, {0.7f, 0.0f, 0.0f});
    CHECK(shownAfter.x == doctest::Approx(shownBefore.x).epsilon(1e-6));
    CHECK(offsetOf(s, 0, {0.7f, 0.0f, 0.0f}) == doctest::Approx(0.8f).epsilon(1e-5));
}

TEST_CASE("a correction over 2 m snaps, and one under 0.1 m is ignored")
{
    ErrorSmoother s;
    const Vec3 sim{0.0f, 0.0f, 0.0f};

    // Snap: the rendered position jumps by the whole error, which is a visible jump.
    s.onCorrection(1, {2.5f, 0.0f, 0.0f}, sim);
    CHECK(s.renderPosition(1, sim) == sim);
    CHECK(s.visibleJumps(1) == 1);

    // Ignore: 5 cm is invisible, so no offset and no jump.
    s.onCorrection(1, {0.05f, 0.0f, 0.0f}, sim);
    CHECK(s.renderPosition(1, sim) == sim);
    CHECK(s.visibleJumps(1) == 1);
}

TEST_CASE("the snap and ignore distances are open bounds: exactly 2 m and exactly 0.1 m smooth")
{
    ErrorSmoother s;
    const Vec3 sim{};
    s.onCorrection(0, {kSnapDistance, 0.0f, 0.0f}, sim);
    CHECK(offsetOf(s, 0, sim) == doctest::Approx(kSnapDistance));
    CHECK(s.visibleJumps(0) == 0);

    s.onCorrection(1, {kIgnoreDistance, 0.0f, 0.0f}, sim);
    CHECK(offsetOf(s, 1, sim) == doctest::Approx(kIgnoreDistance));

    // A hair beyond each bound.
    s.onCorrection(2, {std::nextafter(kSnapDistance, 3.0f), 0.0f, 0.0f}, sim);
    CHECK(s.renderPosition(2, sim) == sim);
    CHECK(s.visibleJumps(2) == 1);
    s.onCorrection(3, {std::nextafter(kIgnoreDistance, 0.0f), 0.0f, 0.0f}, sim);
    CHECK(s.renderPosition(3, sim) == sim);
}

TEST_CASE("a correction that cancels most of a pending offset ends it, and a snap discards one")
{
    ErrorSmoother s;
    const Vec3 origin{};
    s.onCorrection(0, {0.5f, 0.0f, 0.0f}, origin); // an offset of 0.5 m along +x
    // The sim then moves to 0.45 m: the rendered position, 0.5 m, is within 5 cm of it, so no offset is worth keeping.
    s.onCorrection(0, origin, {0.45f, 0.0f, 0.0f});
    CHECK(s.renderPosition(0, {0.45f, 0.0f, 0.0f}) == Vec3{0.45f, 0.0f, 0.0f});
    CHECK(s.visibleJumps(0) == 0);

    s.onCorrection(1, {1.5f, 0.0f, 0.0f}, origin);
    // The sim moves to z = 1: the rendered position is {1.5, 0, 0}, 1.8 m from it, which still smooths.
    s.onCorrection(1, origin, {0.0f, 0.0f, 1.0f});
    CHECK(offsetOf(s, 1, {0.0f, 0.0f, 1.0f}) == doctest::Approx(1.8027756f).epsilon(1e-5));
    CHECK(s.visibleJumps(1) == 0);
    // Then to z = -2: the rendered position, still {1.5, 0, 0}, is 2.5 m from it, so the whole offset goes at once.
    s.onCorrection(1, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, -2.0f});
    CHECK(s.renderPosition(1, {0.0f, 0.0f, -2.0f}) == Vec3{0.0f, 0.0f, -2.0f});
    CHECK(s.visibleJumps(1) == 1);
}

TEST_CASE("the offset is three-dimensional and seats do not affect each other")
{
    ErrorSmoother s;
    s.onCorrection(3, {1.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 0.0f});
    const Vec3 shown = s.renderPosition(3, {0.0f, 0.0f, 0.0f});
    CHECK(shown.x == doctest::Approx(1.0f));
    CHECK(shown.y == doctest::Approx(1.0f));
    CHECK(shown.z == doctest::Approx(1.0f));

    const Vec3 other{4.0f, 5.0f, 6.0f};
    for (uint8_t seat = 0; seat < kr::sim::kMaxKarts; ++seat) {
        if (seat != 3) {
            CHECK(s.renderPosition(seat, other) == other);
            CHECK(s.visibleJumps(seat) == 0);
        }
    }
    s.advanceTick();
    CHECK(s.renderPosition(0, other) == other);
}

TEST_CASE("decay alone never moves the rendered position by more than 0.2 m per tick, so it is never a visible jump")
{
    ErrorSmoother s;
    const Vec3 sim{};
    // The largest offset that smooths: just under 2 m.
    s.onCorrection(0, {1.99f, 0.0f, 0.0f}, sim);
    Vec3 last = s.renderPosition(0, sim);
    float worstStep = 0.0f;
    for (int tick = 0; tick < 200; ++tick) {
        s.advanceTick();
        const Vec3 now = s.renderPosition(0, sim);
        worstStep = std::max(worstStep, length(now - last));
        last = now;
    }
    CHECK(worstStep < 0.2f);
    CHECK(worstStep < kVisibleJump);
    CHECK(s.visibleJumps(0) == 0);
    // Settled exactly, not merely small, and not left decaying toward denormals.
    CHECK(s.renderPosition(0, sim) == sim);
}

TEST_CASE("a seat out of range is harmless, and a non-finite position is a snap, never a NaN offset")
{
    ErrorSmoother s;
    const Vec3 sim{1.0f, 2.0f, 3.0f};
    s.onCorrection(kr::sim::kMaxKarts, {5.0f, 2.0f, 3.0f}, sim);
    s.onCorrection(255, {5.0f, 2.0f, 3.0f}, sim);
    CHECK(s.renderPosition(kr::sim::kMaxKarts, sim) == sim);
    CHECK(s.renderPosition(255, sim) == sim);
    CHECK(s.visibleJumps(255) == 0);
    for (uint8_t seat = 0; seat < kr::sim::kMaxKarts; ++seat) {
        CHECK(s.renderPosition(seat, sim) == sim);
    }

    const float nan = std::nanf("");
    s.onCorrection(0, {nan, 0.0f, 0.0f}, sim);
    CHECK(s.renderPosition(0, sim) == sim);
    CHECK(s.visibleJumps(0) == 1);
    s.advanceTick();
    CHECK(s.renderPosition(0, sim) == sim);
}

// ---- M5 D15 (Task 6): orientation smoothing ----

TEST_CASE("D15: a 30 degree rotation correction draws the old rotation, then decays by at most 0.1 of what is left a "
          "tick, below 1 degree within 45 ticks")
{
    ErrorSmoother s;
    const Vec3 p{1.0f, 0.0f, 2.0f};
    const kr::core::Quat before = yawDeg(10.0), after = yawDeg(40.0);
    s.onCorrection(2, p, p, before, after);
    CHECK(degreesBetween(s.renderRotation(2, after), before) < 1e-3);
    CHECK(s.renderPosition(2, p) == p);
    CHECK(s.visibleJumps(2) == 0);

    double left = degreesBetween(s.renderRotation(2, after), after);
    CHECK(left == doctest::Approx(30.0).epsilon(1e-3));
    int below1 = -1;
    for (int tick = 1; tick <= 45; ++tick) {
        const kr::core::Quat drawn = s.renderRotation(2, after);
        s.advanceTick();
        const double now = degreesBetween(s.renderRotation(2, after), after);
        CHECK(now < left);
        CHECK(degreesBetween(s.renderRotation(2, after), drawn) <= 0.1 * left + 1e-3);
        if (below1 < 0 && now < 1.0) {
            below1 = tick;
        }
        left = now;
    }
    CHECK(below1 > 0);
    // Other seats are untouched, and the offset settles to exactly nothing.
    CHECK(same(s.renderRotation(3, after), after));
    for (int tick = 0; tick < 200; ++tick) {
        s.advanceTick();
    }
    CHECK(same(s.renderRotation(2, after), after));
}

TEST_CASE("D15: a rotation correction over 60 degrees snaps, one under 1 degree is ignored, and neither is a visible "
          "jump")
{
    ErrorSmoother s;
    const Vec3 p{};
    s.onCorrection(0, p, p, yawDeg(0.0), yawDeg(70.0));
    CHECK(same(s.renderRotation(0, yawDeg(70.0)), yawDeg(70.0)));
    s.onCorrection(1, p, p, yawDeg(20.0), yawDeg(20.5));
    CHECK(same(s.renderRotation(1, yawDeg(20.5)), yawDeg(20.5)));
    // 59 degrees still smooths.
    s.onCorrection(2, p, p, yawDeg(0.0), yawDeg(59.0));
    CHECK(degreesBetween(s.renderRotation(2, yawDeg(59.0)), yawDeg(0.0)) < 1e-2);
    for (uint8_t seat = 0; seat < 3; ++seat) {
        CHECK(s.visibleJumps(seat) == 0);
    }
}

TEST_CASE("D15: q and -q are one rotation, a second correction adds to a pending offset, and a NaN rotation never "
          "poisons it")
{
    ErrorSmoother s;
    const Vec3 p{};
    const kr::core::Quat a = yawDeg(10.0), b = yawDeg(30.0);
    const kr::core::Quat minusB{-b.x, -b.y, -b.z, -b.w};
    s.onCorrection(0, p, p, a, minusB);
    CHECK(degreesBetween(s.renderRotation(0, minusB), a) < 1e-3);
    // The kart is corrected again before the offset has gone: what is drawn still does not move.
    const kr::core::Quat drawn = s.renderRotation(0, minusB);
    s.onCorrection(0, p, p, minusB, yawDeg(45.0));
    CHECK(degreesBetween(s.renderRotation(0, yawDeg(45.0)), drawn) < 1e-3);

    const float nan = std::nanf("");
    s.onCorrection(1, p, p, a, kr::core::Quat{nan, 0.0f, 0.0f, 1.0f});
    const kr::core::Quat drawnNan = s.renderRotation(1, b);
    CHECK(same(drawnNan, b));
    // Out of range: harmless.
    s.onCorrection(kr::sim::kMaxKarts, p, p, a, b);
    CHECK(same(s.renderRotation(kr::sim::kMaxKarts, b), b));
}
} // TEST_SUITE("net/smoothing")
