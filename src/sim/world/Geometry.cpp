// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/world/Geometry.hpp"

#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"

#include <algorithm>
#include <cassert>
#include <cstddef>

namespace kr::sim {

using core::cross;
using core::dot;
using core::Vec3;

float closestSegmentSegment(const Segment& p, const Segment& q, Vec3& onP, Vec3& onQ, float* sOut)
{
    assert(core::simFpStateActive());
    // Squared lengths this small are points: a segment that short has no direction to divide by.
    constexpr float kEps = 1.0e-9f;
    const Vec3 d1 = p.b - p.a;
    const Vec3 d2 = q.b - q.a;
    const Vec3 r = p.a - q.a;
    const float a = dot(d1, d1);
    const float e = dot(d2, d2);
    const float f = dot(d2, r);
    float s = 0.0f;
    float t = 0.0f;
    if (a <= kEps && e <= kEps) {
        // Both are points.
    } else if (a <= kEps) {
        t = core::clamp(f / e, 0.0f, 1.0f);
    } else {
        const float c = dot(d1, r);
        if (e <= kEps) {
            s = core::clamp(-c / a, 0.0f, 1.0f);
        } else {
            const float b = dot(d1, d2);
            const float denom = a * e - b * b; // 0 for parallel segments
            s = denom != 0.0f ? core::clamp((b * f - c * e) / denom, 0.0f, 1.0f) : 0.0f;
            t = (b * s + f) / e;
            if (t < 0.0f) {
                t = 0.0f;
                s = core::clamp(-c / a, 0.0f, 1.0f);
            } else if (t > 1.0f) {
                t = 1.0f;
                s = core::clamp((b - c) / a, 0.0f, 1.0f);
            }
        }
    }
    onP = p.a + d1 * s;
    onQ = q.a + d2 * t;
    if (sOut != nullptr) {
        *sOut = s;
    }
    return core::length(onQ - onP);
}

float distancePointSegment(Vec3 p, const Segment& s)
{
    assert(core::simFpStateActive());
    const Vec3 ab = s.b - s.a;
    const float denom = dot(ab, ab);
    const float t = denom > 1.0e-12f ? core::clamp(dot(p - s.a, ab) / denom, 0.0f, 1.0f) : 0.0f;
    return core::length(p - (s.a + ab * t));
}

bool sweepSphereCapsule(Vec3 start, Vec3 delta, const Segment& capsule, float radiusSum, float& tHit)
{
    assert(core::simFpStateActive());
    if (distancePointSegment(start, capsule) <= radiusSum) {
        tHit = 0.0f;
        return true;
    }
    // The sphere's centre travels a segment. Where it comes closest to the capsule's axis is the latest it can
    // first touch, and none of the segment within radiusSum of the axis is a miss.
    Vec3 onPath;
    Vec3 onAxis;
    float closest = 0.0f;
    if (closestSegmentSegment({start, start + delta}, capsule, onPath, onAxis, &closest) > radiusSum) {
        return false;
    }
    // The distance along the path to the axis is convex, so it is above radiusSum at 0 and at or below it at
    // `closest`, and crosses once: bisect for the crossing. hi always stays inside, so tHit is a touch late, never
    // early.
    float lo = 0.0f;
    float hi = closest;
    for (int i = 0; i < 14; ++i) {
        const float mid = 0.5f * (lo + hi);
        if (distancePointSegment(start + delta * mid, capsule) <= radiusSum) {
            hi = mid;
        } else {
            lo = mid;
        }
    }
    tHit = hi;
    return true;
}

Segment kartSegment(const HandlingDef& h, const KartState& k)
{
    assert(core::simFpStateActive());
    const Vec3 axis = core::rotate(k.orientation, Vec3{0.0f, 0.0f, 1.0f}) * h.chassisHalfLen;
    return {k.position - axis, k.position + axis};
}

float kartPairPenetration(const HandlingDef& h, const KartState& a, const KartState& b)
{
    assert(core::simFpStateActive());
    Vec3 onA;
    Vec3 onB;
    const float dist = closestSegmentSegment(kartSegment(h, a), kartSegment(h, b), onA, onB);
    return std::max(0.0f, 2.0f * h.chassisRadius - dist);
}

Vec3 clipToPlanes(Vec3 v, std::span<const Vec3> normals)
{
    assert(core::simFpStateActive());
    // A velocity may graze a plane by this much without counting as moving into it.
    constexpr float kEps = 1.0e-6f;
    // Two normals closer to parallel than this make no crease: their cross product has no direction to follow.
    constexpr float kMinCrease = 1.0e-4f;
    const auto allowed = [&](Vec3 c) {
        return std::ranges::all_of(normals, [&](Vec3 n) { return dot(c, n) >= -kEps; });
    };
    if (allowed(v)) {
        return v;
    }
    for (const Vec3 n : normals) { // slide along one plane
        const float d = dot(v, n);
        if (d >= 0.0f) {
            continue;
        }
        const Vec3 c = v - n * d;
        if (allowed(c)) {
            return c;
        }
    }
    for (size_t i = 0; i < normals.size(); ++i) { // slide along a crease of two planes
        for (size_t j = i + 1; j < normals.size(); ++j) {
            Vec3 dir = cross(normals[i], normals[j]);
            const float len = core::length(dir);
            if (len < kMinCrease) {
                continue;
            }
            dir = dir / len;
            const Vec3 c = dir * dot(v, dir);
            if (allowed(c)) {
                return c;
            }
        }
    }
    return {}; // boxed in
}

} // namespace kr::sim
