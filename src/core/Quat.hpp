// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A rotation as a quaternion, header-only and built from + - * / and sqrt only (see Vec3.hpp
// for why that keeps results bit-identical everywhere).
#pragma once

#include "core/Vec3.hpp"

#include <cmath>
#include <type_traits>

namespace kr::core {

// (x, y, z) is axis * sin(angle / 2) and w is cos(angle / 2), so the default is the identity
// rotation. Right-handed: a positive angle turns counter-clockwise looking down the axis
// towards the origin.
//
// rotate() and conjugate() as an inverse expect a unit quaternion. Each product rounds, so a
// long chain of them drifts from unit length by about one ulp per step: renormalise with
// q = normalized(q), for example once per tick.
struct Quat {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;
};

// ADR-002 rule 1: Quat sits inside sim structs that rollback copies and the state hash covers,
// so it must stay four floats and nothing else: 16 bytes, no padding, trivially copyable.
static_assert(sizeof(Quat) == 16 && std::is_trivially_copyable_v<Quat>);

// Hamilton product. As with matrices, a * b applies b first and then a.
[[nodiscard]] constexpr Quat operator*(Quat a, Quat b)
{
    return {
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
    };
}

// The inverse rotation, for a unit quaternion: same angle about the opposite axis.
[[nodiscard]] constexpr Quat conjugate(Quat q)
{
    return {-q.x, -q.y, -q.z, q.w};
}

// q scaled to unit length. A quaternion with no orientation gives the identity, never NaN: the
// zero quaternion, a NaN or infinite component, or a squared norm that overflows or underflows
// (as for Vec3). A NaN rotation would otherwise poison every pose built on it.
[[nodiscard]] inline Quat normalized(Quat q)
{
    const float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (!std::isfinite(len) || len == 0.0f) {
        return {};
    }
    return {q.x / len, q.y / len, q.z / len, q.w / len};
}

// q v q^-1 for a unit q, written as v + w t + u x t with u = (x, y, z) and t = 2 u x v. That
// is two cross products, with no rotation matrix to build.
[[nodiscard]] constexpr Vec3 rotate(Quat q, Vec3 v)
{
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t = 2.0f * cross(u, v);
    return v + q.w * t + cross(u, t);
}

} // namespace kr::core
