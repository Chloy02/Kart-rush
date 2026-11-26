// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/app/ChaseCamera.hpp"

#include <cmath>

namespace kr::game {

namespace {

constexpr float kPi = 3.14159265358979f;
constexpr float kBehindM = 5.5f, kAboveM = 2.2f;       // the eye
constexpr float kAheadM = 2.0f, kLookUpM = 1.0f;       // the target
constexpr float kHeadingRate = 6.0f, kEyeRate = 12.0f; // per second
constexpr float kSnapJumpM = 10.0f;
constexpr float kMinGroundForward = 0.2f; // a shorter projection: the kart points nearly up or down

bool finite(core::Vec3 v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

// D13's view for a kart at `kart` with its ground heading `yaw` (radians from +z towards +x), unsmoothed.
CameraView ruleView(core::Vec3 kart, float yaw)
{
    const core::Vec3 heading{std::sin(yaw), 0.0f, std::cos(yaw)};
    CameraView view;
    view.eye = kart - heading * kBehindM + view.up * kAboveM;
    view.target = kart + heading * kAheadM + view.up * kLookUpM;
    return view;
}

} // namespace

CameraView ChaseCamera::update(const core::Pose& kart, float dtSeconds)
{
    const core::Quat& q = kart.rotation;
    if (!finite(kart.position) || !std::isfinite(q.x + q.y + q.z + q.w)) {
        // Never a view with eye == target: raylib's look-at turns that into NaNs.
        return started_ ? view_ : ruleView({}, 0.0f);
    }
    // A bad or zero step blends nothing; 1 - exp(-k dt) makes the follower independent of the frame rate.
    const auto blend = [dtSeconds](float rate) { return dtSeconds > 0.0f ? -std::expm1(-rate * dtSeconds) : 0.0f; };
    const bool snap = !started_ || lengthSq(kart.position - kart_) > kSnapJumpM * kSnapJumpM;

    const core::Vec3 forward = rotate(q, {0.0f, 0.0f, 1.0f});
    if (std::hypot(forward.x, forward.z) >= kMinGroundForward) { // false for a NaN, too: the heading stays
        const float want = std::atan2(forward.x, forward.z);
        // remainder() wraps the difference into [-pi, pi], so the turn takes the short way and never overshoots.
        yaw_ = snap ? want : yaw_ + std::remainder(want - yaw_, 2.0f * kPi) * blend(kHeadingRate);
    }

    view_ = ruleView(kart.position, yaw_);
    if (!snap) {
        view_.eye = eye_ + (view_.eye - eye_) * blend(kEyeRate);
    }
    eye_ = view_.eye;
    kart_ = kart.position;
    started_ = true;
    return view_;
}

void ChaseCamera::reset()
{
    started_ = false; // the heading is kept: a pose that points up or down still has a previous one
}

} // namespace kr::game
