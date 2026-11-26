// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The chase camera (D13): the rule behind and above the kart's facing, its smoothing, the snaps, and the inputs that
// must never produce a NaN.
#include "game/app/ChaseCamera.hpp"

#include "core/Pose.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"

#include <algorithm>
#include <cmath>
#include <doctest/doctest.h>
#include <limits>

using kr::core::Pose;
using kr::core::Quat;
using kr::core::Vec3;
using kr::game::CameraView;
using kr::game::ChaseCamera;

static_assert(kr::game::kNearClipM == 0.3f && kr::game::kFarClipM == 400.0f);

namespace {

constexpr float kPi = 3.14159265358979f;
constexpr Vec3 kUp{0.0f, 1.0f, 0.0f};

float rad(float degrees)
{
    return degrees * kPi / 180.0f;
}

// Rotation about +y by `degrees`: forward {0, 0, 1} turns to {sin, 0, cos}, so +90 faces +x.
Quat yaw(float degrees)
{
    return {0.0f, std::sin(rad(degrees) / 2), 0.0f, std::cos(rad(degrees) / 2)};
}

// Rotation about +x: a positive angle points the nose down.
Quat pitch(float degrees)
{
    return {std::sin(rad(degrees) / 2), 0.0f, 0.0f, std::cos(rad(degrees) / 2)};
}

Pose at(Vec3 position, Quat rotation = {})
{
    return {position, rotation};
}

Vec3 groundHeading(float yawDegrees)
{
    return {std::sin(rad(yawDegrees)), 0.0f, std::cos(rad(yawDegrees))};
}

// The view D13 prescribes for a kart at `position` whose ground heading is `heading`.
CameraView ruleView(Vec3 position, Vec3 heading)
{
    CameraView v;
    v.eye = position - heading * 5.5f + kUp * 2.2f;
    v.target = position + heading * 2.0f + kUp * 1.0f;
    return v;
}

bool finite(Vec3 v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool finite(const CameraView& v)
{
    return finite(v.eye) && finite(v.target) && finite(v.up) && std::isfinite(v.fovyDegrees);
}

float distance(Vec3 a, Vec3 b)
{
    return kr::core::length(a - b);
}

bool sameView(const CameraView& a, const CameraView& b)
{
    return a.eye == b.eye && a.target == b.target && a.up == b.up && a.fovyDegrees == b.fovyDegrees;
}

// The camera's smoothed heading as a yaw in degrees, read back from the target: it sits 2 m along the heading.
float headingYaw(const CameraView& view, Vec3 kart)
{
    const Vec3 d = view.target - kart;
    return std::atan2(d.x, d.z) * 180.0f / kPi;
}

} // namespace

TEST_SUITE("game/chase-camera") {
TEST_CASE("the first view is D13's rule, with a heading on the ground plane")
{
    ChaseCamera cam;
    // Yawed 30 degrees and pitched 10: the heading is the forward projected onto the ground.
    const Vec3 kart{10.0f, 0.5f, -20.0f};
    const CameraView v = cam.update(at(kart, yaw(30.0f) * pitch(10.0f)), 1.0f / 60.0f);
    const CameraView want = ruleView(kart, groundHeading(30.0f));
    CHECK(distance(v.eye, want.eye) < 1e-4f);
    CHECK(distance(v.target, want.target) < 1e-4f);
    CHECK(v.up == kUp);
    CHECK(v.fovyDegrees == 55.0f);
}

TEST_CASE("a 90 degree yaw step: within 5 degrees after 1 s, never overshooting, at any frame rate")
{
    const Vec3 kart{};
    float yawAtQuarterSecond[2] = {};
    int run = 0;
    for (const int hz : {60, 120}) {
        ChaseCamera cam;
        (void)cam.update(at(kart), 1.0f / static_cast<float>(hz));
        float last = 0.0f;
        CameraView v;
        for (int i = 1; i <= hz; ++i) {
            v = cam.update(at(kart, yaw(90.0f)), 1.0f / static_cast<float>(hz));
            const float now = headingYaw(v, kart);
            CHECK(now >= last - 1e-3f);  // turns one way
            CHECK(now <= 90.0f + 1e-3f); // never past the new heading
            last = now;
            if (i == hz / 4) {
                yawAtQuarterSecond[run] = now;
            }
        }
        CHECK(headingYaw(v, kart) > 85.0f);
        ++run;
    }
    // 1 - exp(-6 t) does not depend on the step: 90 * (1 - exp(-1.5)) = 69.9 degrees at 0.25 s.
    CHECK(yawAtQuarterSecond[0] == doctest::Approx(yawAtQuarterSecond[1]).epsilon(0.001));
    CHECK(yawAtQuarterSecond[0] == doctest::Approx(90.0f * (1.0f - std::exp(-1.5f))).epsilon(0.002));
}

TEST_CASE("a 180 degree turn picks a side and arrives, never a NaN")
{
    ChaseCamera cam;
    (void)cam.update(at({}), 1.0f / 60.0f);
    CameraView v;
    for (int i = 0; i < 120; ++i) {
        v = cam.update(at({}, yaw(180.0f)), 1.0f / 60.0f);
        REQUIRE(finite(v));
    }
    CHECK(distance(v.target, ruleView({}, {0.0f, 0.0f, -1.0f}).target) < 0.01f);
}

TEST_CASE("a turn across the 180 degree seam takes the short way")
{
    ChaseCamera cam;
    (void)cam.update(at({}, yaw(170.0f)), 1.0f / 60.0f);
    for (int i = 0; i < 60; ++i) { // to 190 = -170: always within 10 degrees of 180, never round through 0
        const CameraView v = cam.update(at({}, yaw(-170.0f)), 1.0f / 60.0f);
        CHECK(std::fabs(std::remainder(headingYaw(v, {}) - 180.0f, 360.0f)) <= 10.01f);
    }
}

TEST_CASE("reversing never swings the camera round")
{
    ChaseCamera cam;
    const Vec3 forward = groundHeading(40.0f);
    const Quat facing = yaw(40.0f);
    (void)cam.update(at({}, facing), 1.0f / 60.0f);
    for (int i = 1; i <= 120; ++i) { // 2 s at -10 m/s along the kart's forward
        const Vec3 kart = forward * (-10.0f * static_cast<float>(i) / 60.0f);
        const CameraView v = cam.update(at(kart, facing), 1.0f / 60.0f);
        CHECK(kr::core::dot(v.eye - kart, forward) < 0.0f);
        CHECK(kr::core::dot(v.target - kart, forward) > 0.0f);
    }
}

TEST_CASE("frame-rate independence: 1 s at 20 m/s then rest ends in the same place at 60 and 120 Hz")
{
    // An exponential follower lags v/k - v*dt/2 while moving, so the two step sizes differ by about 8 cm until rest.
    const Quat facing = yaw(-25.0f);
    const Vec3 forward = groundHeading(-25.0f);
    Vec3 eyeEnd[2], eyeEarly[2];
    int run = 0;
    for (const int hz : {60, 120}) {
        ChaseCamera cam;
        const float dt = 1.0f / static_cast<float>(hz);
        (void)cam.update(at({}, facing), dt);
        CameraView moving;
        for (int i = 1; i <= hz; ++i) { // 1 s moving
            moving = cam.update(at(forward * (20.0f * static_cast<float>(i) * dt), facing), dt);
        }
        const Vec3 rest = forward * 20.0f;
        // Pins the 12 per second rate: the steady lag behind the rule's eye is v/k - v*dt/2.
        CHECK(distance(moving.eye, ruleView(rest, forward).eye) ==
              doctest::Approx(20.0f / 12.0f - 10.0f * dt).epsilon(0.02));
        for (int i = 1; i <= hz; ++i) { // 1 s at rest
            const CameraView v = cam.update(at(rest, facing), dt);
            if (i == hz / 4) {
                eyeEarly[run] = v.eye;
            }
            eyeEnd[run] = v.eye;
        }
        ++run;
    }
    CHECK(distance(eyeEnd[0], eyeEnd[1]) < 0.02f);
    CHECK(distance(eyeEarly[0], eyeEarly[1]) < 0.02f); // 0.25 s in, a step-size-blind rate would still show
}

TEST_CASE("a jump of more than 10 m snaps, a smaller one is followed")
{
    ChaseCamera cam;
    (void)cam.update(at({}), 1.0f / 60.0f);

    const CameraView near = cam.update(at({9.0f, 0.0f, 0.0f}), 1.0f / 60.0f);
    CHECK(distance(near.eye, ruleView({9.0f, 0.0f, 0.0f}, groundHeading(0.0f)).eye) > 1.0f);

    // The kill-height re-placement: 50 m away, facing another way: the view is the rule at once.
    const Vec3 far{50.0f, 0.0f, 0.0f};
    const CameraView v = cam.update(at(far, yaw(90.0f)), 1.0f / 60.0f);
    const CameraView want = ruleView(far, groundHeading(90.0f));
    CHECK(distance(v.eye, want.eye) < 1e-4f);
    CHECK(distance(v.target, want.target) < 1e-4f);
}

TEST_CASE("reset() makes the next call a snap")
{
    ChaseCamera cam;
    (void)cam.update(at({}), 1.0f / 60.0f);
    cam.reset();
    const Vec3 kart{3.0f, 0.0f, 4.0f}; // well under 10 m away
    const CameraView v = cam.update(at(kart, yaw(90.0f)), 1.0f / 60.0f);
    CHECK(distance(v.eye, ruleView(kart, groundHeading(90.0f)).eye) < 1e-4f);
}

TEST_CASE("roll and pitch never produce a NaN, and the camera never rolls")
{
    const Vec3 kart{1.0f, 2.0f, 3.0f};
    const Quat rolled180{0.0f, 0.0f, 1.0f, 0.0f};

    ChaseCamera upright, upsideDown;
    const CameraView a = upright.update(at(kart, yaw(20.0f)), 1.0f / 60.0f);
    const CameraView b = upsideDown.update(at(kart, yaw(20.0f) * rolled180), 1.0f / 60.0f);
    CHECK(distance(a.eye, b.eye) < 1e-4f);
    CHECK(distance(a.target, b.target) < 1e-4f);
    CHECK(b.up == kUp);

    // Pitched 90: the projection is empty, so the heading of the previous call stays.
    ChaseCamera cam;
    const CameraView before = cam.update(at(kart, yaw(40.0f)), 1.0f / 60.0f);
    const CameraView straightDown = cam.update(at(kart, yaw(40.0f) * pitch(90.0f)), 1.0f / 60.0f);
    REQUIRE(finite(straightDown));
    CHECK(distance(straightDown.eye, before.eye) < 1e-4f);
    CHECK(distance(straightDown.target, before.target) < 1e-4f);

    // Straight up, with no previous heading: some finite view.
    ChaseCamera fresh;
    CHECK(finite(fresh.update(at(kart, pitch(-90.0f)), 1.0f / 60.0f)));

    // The 0.2 threshold: 80 degrees (projection 0.17) keeps the heading, 75 degrees (0.26) follows the yaw.
    ChaseCamera steep;
    (void)steep.update(at(kart, yaw(0.0f)), 1.0f / 60.0f);
    const CameraView kept = steep.update(at(kart, yaw(90.0f) * pitch(80.0f)), 1.0f);
    CHECK(std::fabs(headingYaw(kept, kart)) < 0.01f);
    const CameraView followed = steep.update(at(kart, yaw(90.0f) * pitch(75.0f)), 100.0f);
    CHECK(headingYaw(followed, kart) == doctest::Approx(90.0f).epsilon(1e-3));
}

TEST_CASE("a non-finite pose leaves the view unchanged")
{
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    constexpr float inf = std::numeric_limits<float>::infinity();
    const Pose bad[] = {
        at({nan, 0.0f, 0.0f}),           at({0.0f, inf, 0.0f}),           at({0.0f, 0.0f, -inf}),
        at({}, {nan, 0.0f, 0.0f, 1.0f}), at({}, {0.0f, 0.0f, 0.0f, inf}),
    };
    ChaseCamera cam;
    (void)cam.update(at({5.0f, 0.0f, 5.0f}, yaw(10.0f)), 1.0f / 60.0f);
    const CameraView last = cam.update(at({5.5f, 0.0f, 5.0f}, yaw(10.0f)), 1.0f / 60.0f);
    for (const Pose& p : bad) {
        CHECK(sameView(cam.update(p, 1.0f / 60.0f), last));
    }
    // The bad calls changed no state: the next good one follows from `last`, as if they never happened.
    ChaseCamera twin;
    (void)twin.update(at({5.0f, 0.0f, 5.0f}, yaw(10.0f)), 1.0f / 60.0f);
    (void)twin.update(at({5.5f, 0.0f, 5.0f}, yaw(10.0f)), 1.0f / 60.0f);
    const Pose next = at({6.0f, 0.0f, 5.0f}, yaw(10.0f));
    CHECK(sameView(cam.update(next, 1.0f / 60.0f), twin.update(next, 1.0f / 60.0f)));
}

TEST_CASE("a non-finite pose before any finite one gets the identity pose's snap view, never eye == target")
{
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    ChaseCamera cam;
    const CameraView v = cam.update(at({nan, nan, nan}), 1.0f / 60.0f);
    const CameraView want = ruleView({}, {0.0f, 0.0f, 1.0f});
    CHECK(distance(v.eye, want.eye) < 1e-4f);
    CHECK(distance(v.target, want.target) < 1e-4f);
    CHECK(v.eye != v.target);
    // It was no pose: the first real one still snaps.
    const Vec3 kart{3.0f, 0.0f, 4.0f};
    const CameraView real = cam.update(at(kart, yaw(90.0f)), 1.0f / 60.0f);
    CHECK(distance(real.eye, ruleView(kart, groundHeading(90.0f)).eye) < 1e-4f);
}

TEST_CASE("a bad step size never produces a NaN")
{
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    ChaseCamera cam;
    (void)cam.update(at({}), 1.0f / 60.0f);
    for (const float dt : {nan, -1.0f, std::numeric_limits<float>::infinity(), 0.0f}) {
        CHECK(finite(cam.update(at({1.0f, 0.0f, 0.0f}, yaw(30.0f)), dt)));
    }
}
} // TEST_SUITE("game/chase-camera")
