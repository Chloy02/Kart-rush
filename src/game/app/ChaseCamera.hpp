// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The chase camera (D13): behind and above the kart, following its facing, never its velocity, so reversing never
// swings it round (spec §3). It does not collide (rule P4).
#pragma once

#include "core/Pose.hpp"
#include "core/Vec3.hpp"

namespace kr::game {

inline constexpr float kNearClipM = 0.3f, kFarClipM = 400.0f; // ADR-001

struct CameraView {
    core::Vec3 eye, target, up{0.0f, 1.0f, 0.0f};
    float fovyDegrees = 55.0f;
};

class ChaseCamera {
  public:
    // The view for the kart at `kart`, dtSeconds after the previous call. The first call, a call after reset(), and a
    // call after the kart moved more than 10 m since the previous one all snap behind it. A non-finite pose returns
    // the previous view unchanged (the identity pose's snap view, if there is none yet).
    [[nodiscard]] CameraView update(const core::Pose& kart, float dtSeconds);
    void reset();

  private:
    bool started_ = false;
    float yaw_ = 0.0f;      // the smoothed ground heading, radians from +z towards +x
    core::Vec3 kart_, eye_; // as of the previous call
    CameraView view_;
};

} // namespace kr::game
