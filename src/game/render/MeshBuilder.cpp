// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/render/MeshBuilder.hpp"

#include "core/MathUtil.hpp"
#include "game/render/Palette.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <span>
#include <utility>

namespace kr::game {

namespace {

using core::Vec3;

// A direction under `m`'s inverse transpose, unit length: the normal of a surface that `m` stretched. Right-handed
// maps only.
Vec3 transformNormal(const Xform& m, Vec3 n)
{
    return core::normalized(cross(m.y, m.z) * n.x + cross(m.z, m.x) * n.y + cross(m.x, m.y) * n.z);
}

// A convex planar polygon as one fan of shared vertices with its face normal, wound to face `outward`.
void fan(MeshBuilder& b, std::span<const Vec3> pts, Rgba8 color, Vec3 outward)
{
    if (pts.size() < 3) {
        return;
    }
    Vec3 n = cross(pts[1] - pts[0], pts[2] - pts[0]);
    const float len = length(n);
    if (!(len >= 1.0e-9f)) { // also a NaN
        return;
    }
    const bool flip = dot(n, outward) < 0.0f;
    n = (flip ? -n : n) / len;
    const auto base = static_cast<uint32_t>(b.vertices.size());
    for (const Vec3& p : pts) {
        b.vertices.push_back({p, n, color});
    }
    for (uint32_t i = 1; i + 1 < pts.size(); ++i) {
        b.indices.push_back(base);
        b.indices.push_back(base + (flip ? i + 1 : i));
        b.indices.push_back(base + (flip ? i : i + 1));
    }
}

// A quad or a triangle from corners already in world space, facing away from `centre`.
void face(MeshBuilder& b, std::span<const Vec3> pts, Rgba8 color, Vec3 centre)
{
    Vec3 sum;
    for (const Vec3& p : pts) {
        sum += p;
    }
    fan(b, pts, color, sum / static_cast<float>(pts.size()) - centre);
}

} // namespace

Vec3 transformPoint(const Xform& m, Vec3 p)
{
    return m.t + m.x * p.x + m.y * p.y + m.z * p.z;
}

void MeshBuilder::tri(Vec3 a, Vec3 b, Vec3 c, Rgba8 color, Vec3 outward)
{
    const std::array<Vec3, 3> pts{a, b, c};
    fan(*this, pts, color, outward);
}

void MeshBuilder::quad(Vec3 a, Vec3 b, Vec3 c, Vec3 d, Rgba8 color, Vec3 outward)
{
    const std::array<Vec3, 4> pts{a, b, c, d};
    fan(*this, pts, color, outward);
}

void MeshBuilder::box(const Xform& m, Rgba8 side, Rgba8 top, bool skipBottom)
{
    // The cube's faces, +X, -X, +Y, -Y, +Z, -Z, each as four corners.
    static constexpr float kFaces[6][4][3] = {
        {{1, -1, -1}, {1, 1, -1}, {1, 1, 1}, {1, -1, 1}}, {{-1, -1, -1}, {-1, -1, 1}, {-1, 1, 1}, {-1, 1, -1}},
        {{-1, 1, -1}, {-1, 1, 1}, {1, 1, 1}, {1, 1, -1}}, {{-1, -1, -1}, {1, -1, -1}, {1, -1, 1}, {-1, -1, 1}},
        {{-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}}, {{-1, -1, -1}, {-1, 1, -1}, {1, 1, -1}, {1, -1, -1}},
    };
    const Vec3 centre = m.t;
    for (int f = 0; f < 6; ++f) {
        if (skipBottom && f == 3) {
            continue;
        }
        std::array<Vec3, 4> p;
        for (size_t i = 0; i < 4; ++i) {
            p[i] = transformPoint(m, {kFaces[f][i][0], kFaces[f][i][1], kFaces[f][i][2]});
        }
        face(*this, p, f == 2 ? top : side, centre);
    }
}

void MeshBuilder::bevelBox(const Xform& m, Vec3 h, float bv, Rgba8 side, Rgba8 top)
{
    // Three points per corner, one on each adjacent face: P(axis, sx, sy, sz) is the corner's point on `axis`'s face.
    const auto P = [&](int axis, float sx, float sy, float sz) {
        Vec3 p{sx * (h.x - bv), sy * (h.y - bv), sz * (h.z - bv)};
        if (axis == 0) {
            p.x = sx * h.x;
        } else if (axis == 1) {
            p.y = sy * h.y;
        } else {
            p.z = sz * h.z;
        }
        return transformPoint(m, p);
    };
    const Vec3 c = m.t;
    const auto quadFace = [&](Vec3 a, Vec3 b, Vec3 cc, Vec3 d, Rgba8 color) {
        face(*this, std::array<Vec3, 4>{a, b, cc, d}, color, c);
    };
    const Rgba8 edge = pal::shade(side, 1.08f);
    for (const float s : {-1.0f, 1.0f}) {
        quadFace(P(0, s, -1, -1), P(0, s, 1, -1), P(0, s, 1, 1), P(0, s, -1, 1), side);
        quadFace(P(1, -1, s, -1), P(1, 1, s, -1), P(1, 1, s, 1), P(1, -1, s, 1), s > 0 ? top : side);
        quadFace(P(2, -1, -1, s), P(2, 1, -1, s), P(2, 1, 1, s), P(2, -1, 1, s), side);
    }
    for (const float a : {-1.0f, 1.0f}) {
        for (const float b : {-1.0f, 1.0f}) {
            quadFace(P(0, a, b, -1), P(1, a, b, -1), P(1, a, b, 1), P(0, a, b, 1), edge); // along Z
            quadFace(P(1, -1, a, b), P(2, -1, a, b), P(2, 1, a, b), P(1, 1, a, b), b > 0 || a > 0 ? edge : side);
            quadFace(P(0, a, -1, b), P(2, a, -1, b), P(2, a, 1, b), P(0, a, 1, b), edge); // along Y
        }
    }
    for (const float sx : {-1.0f, 1.0f}) {
        for (const float sy : {-1.0f, 1.0f}) {
            for (const float sz : {-1.0f, 1.0f}) {
                face(*this, std::array<Vec3, 3>{P(0, sx, sy, sz), P(1, sx, sy, sz), P(2, sx, sy, sz)}, edge, c);
            }
        }
    }
}

void MeshBuilder::wedge(const Xform& m, Rgba8 side, Rgba8 top)
{
    const Vec3 a = transformPoint(m, {-1, 0, -1}), b = transformPoint(m, {1, 0, -1});
    const Vec3 c = transformPoint(m, {1, 0, 1}), d = transformPoint(m, {-1, 0, 1});
    const Vec3 e = transformPoint(m, {-1, 1, 1}), f = transformPoint(m, {1, 1, 1});
    const Vec3 inside = transformPoint(m, {0, 1.0f / 3.0f, 1.0f / 3.0f}); // the centroid of the profile
    face(*this, std::array<Vec3, 4>{a, b, f, e}, top, inside);            // the slope
    face(*this, std::array<Vec3, 4>{d, c, f, e}, side, inside);           // the vertical face
    face(*this, std::array<Vec3, 4>{a, b, c, d}, side, inside);           // the base
    face(*this, std::array<Vec3, 3>{a, d, e}, side, inside);
    face(*this, std::array<Vec3, 3>{b, c, f}, side, inside);
}

void MeshBuilder::prism(const Xform& m, int segments, float r0, float r1, float h, Rgba8 side, Rgba8 cap,
                        bool capBottom, bool capTop)
{
    const auto n = static_cast<size_t>(segments);
    std::vector<Vec3> bottom(n), top(n);
    const float step = core::kTwoPi / static_cast<float>(segments);
    for (size_t i = 0; i < n; ++i) {
        const float a = step * static_cast<float>(i);
        bottom[i] = transformPoint(m, {r0 * std::cos(a), 0.0f, r0 * std::sin(a)});
        top[i] = transformPoint(m, {r1 * std::cos(a), h, r1 * std::sin(a)});
    }
    const Vec3 apex = transformPoint(m, {0.0f, h, 0.0f}), origin = transformPoint(m, {});
    const Vec3 onAxis = transformPoint(m, {0.0f, 0.5f * h, 0.0f});
    for (size_t i = 0; i < n; ++i) {
        const size_t j = (i + 1) % n;
        // Outward: from the axis to the face, at mid height.
        const float am = step * (static_cast<float>(i) + 0.5f);
        const float rm = 0.5f * (r0 + r1);
        const Vec3 out = transformPoint(m, {rm * std::cos(am), 0.5f * h, rm * std::sin(am)}) - onAxis;
        if (r1 <= 0.0f) {
            tri(bottom[i], bottom[j], apex, side, out);
        } else if (r0 <= 0.0f) {
            tri(origin, top[j], top[i], side, out);
        } else {
            quad(bottom[i], bottom[j], top[j], top[i], side, out);
        }
    }
    if (capBottom && r0 > 0.0f) {
        fan(*this, bottom, cap, -m.y);
    }
    if (capTop && r1 > 0.0f) {
        fan(*this, top, cap, m.y);
    }
}

void MeshBuilder::sphere(const Xform& m, int segments, int rings, Rgba8 color)
{
    const Vec3 centre = m.t;
    const auto base = static_cast<uint32_t>(vertices.size());
    const auto add = [&](Vec3 local) {
        vertices.push_back({transformPoint(m, local), transformNormal(m, local), color});
    };
    add({0, 1, 0}); // the north pole
    for (int r = 1; r < rings; ++r) {
        const float phi = core::kPi * static_cast<float>(r) / static_cast<float>(rings);
        for (int s = 0; s < segments; ++s) {
            const float th = core::kTwoPi * static_cast<float>(s) / static_cast<float>(segments);
            add({std::sin(phi) * std::cos(th), std::cos(phi), std::sin(phi) * std::sin(th)});
        }
    }
    add({0, -1, 0}); // the south pole
    const auto south = static_cast<uint32_t>(vertices.size() - 1);
    const auto ring = [&](int r, int s) {
        return base + 1 + static_cast<uint32_t>((r - 1) * segments + (s % segments));
    };
    const auto emit = [&](uint32_t a, uint32_t b, uint32_t c) {
        const Vec3 pa = vertices[a].position, pb = vertices[b].position, pc = vertices[c].position;
        if (dot(cross(pb - pa, pc - pa), (pa + pb + pc) / 3.0f - centre) < 0.0f) {
            std::swap(b, c);
        }
        indices.insert(indices.end(), {a, b, c});
    };
    for (int s = 0; s < segments; ++s) {
        emit(base, ring(1, s), ring(1, s + 1));
        emit(south, ring(rings - 1, s + 1), ring(rings - 1, s));
        for (int r = 1; r + 1 < rings; ++r) {
            emit(ring(r, s), ring(r + 1, s), ring(r + 1, s + 1));
            emit(ring(r, s), ring(r + 1, s + 1), ring(r, s + 1));
        }
    }
}

std::vector<MeshData> MeshBuilder::split() const
{
    std::vector<MeshData> parts;
    constexpr uint32_t kNone = ~uint32_t{0};
    std::vector<uint32_t> partOf(vertices.size(), kNone); // the part a vertex was last copied into
    std::vector<uint16_t> slot(vertices.size(), 0);       // and where in it
    MeshData part;
    const auto flush = [&] {
        if (!part.indices.empty()) {
            parts.push_back(std::move(part));
        }
        part = {};
    };
    for (size_t t = 0; t + 2 < indices.size(); t += 3) {
        // The worst case is three new vertices.
        if (part.vertices.size() + 3 > kMaxMeshVertices) {
            flush();
        }
        for (size_t k = 0; k < 3; ++k) {
            const uint32_t v = indices[t + k];
            if (partOf[v] != parts.size()) {
                partOf[v] = static_cast<uint32_t>(parts.size());
                slot[v] = static_cast<uint16_t>(part.vertices.size());
                part.vertices.push_back(vertices[v]);
            }
            part.indices.push_back(slot[v]);
        }
    }
    flush();
    return parts;
}

} // namespace kr::game
