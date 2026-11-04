// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A 3-component float vector. Header-only and built from + - * / and sqrt, which IEEE 754
// rounds exactly: the results are the same bits on every compiler and CPU, provided nothing
// fuses a * b + c (core compiles with -ffp-contract=off, ADR-002). Each expression below
// fixes its own evaluation order, so no result depends on what the optimiser prefers.
#pragma once

#include <cmath>
#include <type_traits>

namespace kr::core {

struct Vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};

// ADR-002 rule 1: Vec3 sits inside sim structs that rollback copies and the state hash covers,
// so it must stay three floats and nothing else: 12 bytes, no padding, trivially copyable.
static_assert(sizeof(Vec3) == 12 && std::is_trivially_copyable_v<Vec3>);

[[nodiscard]] constexpr Vec3 operator+(Vec3 a, Vec3 b)
{
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

[[nodiscard]] constexpr Vec3 operator-(Vec3 a, Vec3 b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

[[nodiscard]] constexpr Vec3 operator-(Vec3 v)
{
    return {-v.x, -v.y, -v.z};
}

[[nodiscard]] constexpr Vec3 operator*(Vec3 v, float s)
{
    return {v.x * s, v.y * s, v.z * s};
}

[[nodiscard]] constexpr Vec3 operator*(float s, Vec3 v)
{
    return v * s;
}

// Divides each component, rather than multiplying by 1 / s, so every component is the
// correctly rounded quotient.
[[nodiscard]] constexpr Vec3 operator/(Vec3 v, float s)
{
    return {v.x / s, v.y / s, v.z / s};
}

// Each compound assignment is its binary operator with the result stored back, so a += b gives
// the very bits of a = a + b. They return the left operand, as the built-in ones do, and so are
// not [[nodiscard]].
constexpr Vec3& operator+=(Vec3& a, Vec3 b)
{
    return a = a + b;
}

constexpr Vec3& operator-=(Vec3& a, Vec3 b)
{
    return a = a - b;
}

constexpr Vec3& operator*=(Vec3& v, float s)
{
    return v = v * s;
}

constexpr Vec3& operator/=(Vec3& v, float s)
{
    return v = v / s;
}

// Exact comparison, with IEEE rules: -0 equals +0, and a NaN component is never equal.
[[nodiscard]] constexpr bool operator==(Vec3 a, Vec3 b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

[[nodiscard]] constexpr bool operator!=(Vec3 a, Vec3 b)
{
    return !(a == b);
}

[[nodiscard]] constexpr float dot(Vec3 a, Vec3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

// Right-handed: cross({1,0,0}, {0,1,0}) is {0,0,1}.
[[nodiscard]] constexpr Vec3 cross(Vec3 a, Vec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

[[nodiscard]] constexpr float lengthSq(Vec3 v)
{
    return dot(v, v);
}

// sqrt is the only non-arithmetic operation, and it is correctly rounded too. Not constexpr:
// std::sqrt is not, and GCC accepts it in a constant expression only as an extension.
[[nodiscard]] inline float length(Vec3 v)
{
    return std::sqrt(lengthSq(v));
}

// v scaled to length 1. A vector with no direction gives {0,0,0}, never NaN: the zero vector,
// a NaN or infinite component, a squared length that overflows (components above roughly
// 1e19), and one that underflows to zero (tiny components: below roughly 1e-19 once
// flush-to-zero is on, as it is in the simulation). Callers need not guard a zero velocity or
// a pair of coincident points, and a bad value cannot spread through a normalisation.
// (Everything else in this header lets NaN propagate.)
[[nodiscard]] inline Vec3 normalized(Vec3 v)
{
    const float len = length(v);
    if (!std::isfinite(len) || len == 0.0f) {
        return {};
    }
    return v / len;
}

} // namespace kr::core
