// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A pose: a position and a rotation, with no scale. Header-only, built from Vec3 and Quat.
#pragma once

#include "core/Quat.hpp"
#include "core/Vec3.hpp"

#include <type_traits>

namespace kr::core {

// Rotation about the origin, then translation. The default is the identity. rotation must be
// a unit quaternion (see Quat).
//
// Named Pose, not Transform: raylib.h declares a global Transform, and ADR-001 says never to
// give one of our types a raylib global type name, even inside our namespace.
struct Pose {
    Vec3 position;
    Quat rotation;
};

// ADR-002 rule 1: Pose sits inside sim structs that rollback copies and the state hash covers,
// so it must stay a Vec3 and a Quat and nothing else: 28 bytes, no padding, trivially copyable.
static_assert(sizeof(Pose) == 28 && std::is_trivially_copyable_v<Pose>);

// Rotate, then translate.
[[nodiscard]] constexpr Vec3 apply(const Pose& pose, Vec3 p)
{
    return rotate(pose.rotation, p) + pose.position;
}

// The pose that applies child first and then parent: it takes a point in child's frame
// straight to the frame parent maps into. apply(compose(parent, child), p) equals
// apply(parent, apply(child, p)) up to rounding (the two forms round differently).
[[nodiscard]] constexpr Pose compose(const Pose& parent, const Pose& child)
{
    return {apply(parent, child.position), parent.rotation * child.rotation};
}

// The pose that undoes the given one: apply(inverse(pose), apply(pose, p)) returns p up to
// rounding.
[[nodiscard]] constexpr Pose inverse(const Pose& pose)
{
    const Quat undo = conjugate(pose.rotation);
    return {-rotate(undo, pose.position), undo};
}

} // namespace kr::core
