#include "Geometry.hpp"

#include "Rng.hpp"

#include <raymath.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <utility>

namespace r1 {

namespace {

Vector3 transformDir(const Matrix& m, Vector3 v)
{
    return {m.m0 * v.x + m.m4 * v.y + m.m8 * v.z, m.m1 * v.x + m.m5 * v.y + m.m9 * v.z,
            m.m2 * v.x + m.m6 * v.y + m.m10 * v.z};
}

Matrix normalMatrix(const Matrix& m) { return MatrixTranspose(MatrixInvert(m)); }

Vector3 centroid(Vector3 a, Vector3 b, Vector3 c) { return Vector3Scale(Vector3Add(Vector3Add(a, b), c), 1.0f / 3.0f); }

// Convex planar polygon as one fan with shared vertices (same face normal).
void fan(MeshBuilder& b, std::vector<Vector3> pts, Color col, Vector3 outward)
{
    const int n = static_cast<int>(pts.size());
    if (n < 3) return;
    Vector3 normal = Vector3CrossProduct(Vector3Subtract(pts[1], pts[0]), Vector3Subtract(pts[2], pts[0]));
    if (Vector3Length(normal) < 1e-9f) return;
    if (Vector3DotProduct(normal, outward) < 0.0f) {
        std::reverse(pts.begin(), pts.end());
        normal = Vector3Negate(normal);
    }
    normal = Vector3Normalize(normal);
    const uint32_t base = static_cast<uint32_t>(b.verts.size());
    for (const Vector3& p : pts) b.verts.push_back({p, normal, col});
    for (int i = 1; i + 1 < n; i++) {
        b.idx.push_back(base);
        b.idx.push_back(base + static_cast<uint32_t>(i));
        b.idx.push_back(base + static_cast<uint32_t>(i + 1));
    }
}

} // namespace

uint32_t MeshBuilder::push(Vector3 p, Vector3 n, Color c)
{
    verts.push_back({p, n, c});
    return static_cast<uint32_t>(verts.size() - 1);
}

void MeshBuilder::tri(Vector3 a, Vector3 b, Vector3 c, Color col, Vector3 outward)
{
    Vector3 n = Vector3CrossProduct(Vector3Subtract(b, a), Vector3Subtract(c, a));
    const float len = Vector3Length(n);
    if (len < 1e-9f) return;
    if (Vector3DotProduct(n, outward) < 0.0f) {
        std::swap(b, c);
        n = Vector3Negate(n);
    }
    n = Vector3Scale(n, 1.0f / len);
    const uint32_t i = push(a, n, col);
    push(b, n, col);
    push(c, n, col);
    idx.insert(idx.end(), {i, i + 1, i + 2});
}

void MeshBuilder::quad(Vector3 a, Vector3 b, Vector3 c, Vector3 d, Color col, Vector3 outward)
{
    fan(*this, {a, b, c, d}, col, outward);
}

void MeshBuilder::box(const Matrix& m, Color side, Color top, bool skipBottom)
{
    static const float faces[6][4][3] = {
        {{1, -1, -1}, {1, 1, -1}, {1, 1, 1}, {1, -1, 1}},
        {{-1, -1, -1}, {-1, -1, 1}, {-1, 1, 1}, {-1, 1, -1}},
        {{-1, 1, -1}, {-1, 1, 1}, {1, 1, 1}, {1, 1, -1}},
        {{-1, -1, -1}, {1, -1, -1}, {1, -1, 1}, {-1, -1, 1}},
        {{-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}},
        {{-1, -1, -1}, {-1, 1, -1}, {1, 1, -1}, {1, -1, -1}},
    };
    const Vector3 center = Vector3Transform({0, 0, 0}, m);
    for (int f = 0; f < 6; f++) {
        if (skipBottom && f == 3) continue;
        Vector3 p[4];
        Vector3 sum = {0, 0, 0};
        for (int i = 0; i < 4; i++) {
            p[i] = Vector3Transform({faces[f][i][0], faces[f][i][1], faces[f][i][2]}, m);
            sum = Vector3Add(sum, p[i]);
        }
        const Vector3 out = Vector3Subtract(Vector3Scale(sum, 0.25f), center);
        quad(p[0], p[1], p[2], p[3], f == 2 ? top : side, out);
    }
}

void MeshBuilder::bevelBox(const Matrix& m, Vector3 h, float bv, Color side, Color top)
{
    // Three points per corner, one on each adjacent face.
    auto P = [&](int axis, float sx, float sy, float sz) {
        Vector3 p = {sx * (h.x - bv), sy * (h.y - bv), sz * (h.z - bv)};
        if (axis == 0) p.x = sx * h.x;
        if (axis == 1) p.y = sy * h.y;
        if (axis == 2) p.z = sz * h.z;
        return Vector3Transform(p, m);
    };
    const Vector3 c = Vector3Transform({0, 0, 0}, m);
    auto face = [&](Vector3 a, Vector3 b, Vector3 cc, Vector3 d, Color col) {
        const Vector3 mid = Vector3Scale(Vector3Add(Vector3Add(a, b), Vector3Add(cc, d)), 0.25f);
        quad(a, b, cc, d, col, Vector3Subtract(mid, c));
    };
    const Color edge = shade(side, 1.08f);
    for (float s : {-1.0f, 1.0f}) {
        face(P(0, s, -1, -1), P(0, s, 1, -1), P(0, s, 1, 1), P(0, s, -1, 1), side);
        face(P(1, -1, s, -1), P(1, 1, s, -1), P(1, 1, s, 1), P(1, -1, s, 1), s > 0 ? top : side);
        face(P(2, -1, -1, s), P(2, 1, -1, s), P(2, 1, 1, s), P(2, -1, 1, s), side);
    }
    for (float a : {-1.0f, 1.0f}) {
        for (float b2 : {-1.0f, 1.0f}) {
            face(P(0, a, b2, -1), P(1, a, b2, -1), P(1, a, b2, 1), P(0, a, b2, 1), edge);  // along Z
            face(P(1, -1, a, b2), P(2, -1, a, b2), P(2, 1, a, b2), P(1, 1, a, b2), b2 > 0 || a > 0 ? edge : side);  // along X
            face(P(0, a, -1, b2), P(2, a, -1, b2), P(2, a, 1, b2), P(0, a, 1, b2), edge);  // along Y
        }
    }
    for (float sx : {-1.0f, 1.0f})
        for (float sy : {-1.0f, 1.0f})
            for (float sz : {-1.0f, 1.0f}) {
                const Vector3 a = P(0, sx, sy, sz), b2 = P(1, sx, sy, sz), d = P(2, sx, sy, sz);
                tri(a, b2, d, edge, Vector3Subtract(centroid(a, b2, d), c));
            }
}

void MeshBuilder::prism(const Matrix& m, int segments, float r0, float r1, float h, Color side, Color cap,
                        bool capBottom, bool capTop)
{
    std::vector<Vector3> bottom(static_cast<size_t>(segments)), top(static_cast<size_t>(segments));
    for (int i = 0; i < segments; i++) {
        const float a = 2.0f * PI * static_cast<float>(i) / static_cast<float>(segments);
        bottom[static_cast<size_t>(i)] = Vector3Transform({r0 * std::cos(a), 0.0f, r0 * std::sin(a)}, m);
        top[static_cast<size_t>(i)] = Vector3Transform({r1 * std::cos(a), h, r1 * std::sin(a)}, m);
    }
    const Vector3 apex = Vector3Transform({0.0f, h, 0.0f}, m);
    for (int i = 0; i < segments; i++) {
        const int j = (i + 1) % segments;
        const float am = 2.0f * PI * (static_cast<float>(i) + 0.5f) / static_cast<float>(segments);
        // Outward hint: from the axis to the face, at mid height, in world space.
        const Vector3 onFace = Vector3Transform({std::cos(am) * 0.5f * (r0 + r1), 0.5f * h, std::sin(am) * 0.5f * (r0 + r1)}, m);
        const Vector3 onAxis = Vector3Transform({0.0f, 0.5f * h, 0.0f}, m);
        const Vector3 out = Vector3Subtract(onFace, onAxis);
        const Vector3 b0 = bottom[static_cast<size_t>(i)], b1 = bottom[static_cast<size_t>(j)];
        if (r1 <= 0.0f) {
            tri(b0, b1, apex, side, out);
        } else if (r0 <= 0.0f) {
            tri(Vector3Transform({0, 0, 0}, m), top[static_cast<size_t>(j)], top[static_cast<size_t>(i)], side, out);
        } else {
            quad(b0, b1, top[static_cast<size_t>(j)], top[static_cast<size_t>(i)], side, out);
        }
    }
    const Vector3 down = Vector3Subtract(Vector3Transform({0, -1, 0}, m), Vector3Transform({0, 0, 0}, m));
    if (capBottom && r0 > 0.0f) fan(*this, bottom, cap, down);
    if (capTop && r1 > 0.0f) fan(*this, top, cap, Vector3Negate(down));
}

void MeshBuilder::wedge(const Matrix& m, Color side, Color top)
{
    const Vector3 A = Vector3Transform({-1, 0, -1}, m), B = Vector3Transform({1, 0, -1}, m);
    const Vector3 C = Vector3Transform({1, 0, 1}, m), D = Vector3Transform({-1, 0, 1}, m);
    const Vector3 E = Vector3Transform({-1, 1, 1}, m), F = Vector3Transform({1, 1, 1}, m);
    const Vector3 c = Vector3Transform({0, 1.0f / 3.0f, 1.0f / 3.0f}, m);
    auto out4 = [&](Vector3 a, Vector3 b, Vector3 cc, Vector3 d) {
        return Vector3Subtract(Vector3Scale(Vector3Add(Vector3Add(a, b), Vector3Add(cc, d)), 0.25f), c);
    };
    quad(A, B, F, E, top, out4(A, B, F, E));
    quad(D, C, F, E, side, out4(D, C, F, E));
    tri(A, D, E, side, Vector3Subtract(centroid(A, D, E), c));
    tri(B, C, F, side, Vector3Subtract(centroid(B, C, F), c));
}

void MeshBuilder::sphere(const Matrix& m, int segments, int rings, Color col)
{
    const Matrix nm = normalMatrix(m);
    const Vector3 center = Vector3Transform({0, 0, 0}, m);
    const uint32_t base = static_cast<uint32_t>(verts.size());
    auto add = [&](Vector3 local) {
        push(Vector3Transform(local, m), Vector3Normalize(transformDir(nm, local)), col);
    };
    add({0, 1, 0});  // north pole
    for (int r = 1; r < rings; r++) {
        const float phi = PI * static_cast<float>(r) / static_cast<float>(rings);
        for (int s = 0; s < segments; s++) {
            const float th = 2.0f * PI * static_cast<float>(s) / static_cast<float>(segments);
            add({std::sin(phi) * std::cos(th), std::cos(phi), std::sin(phi) * std::sin(th)});
        }
    }
    add({0, -1, 0});  // south pole
    const uint32_t south = static_cast<uint32_t>(verts.size() - 1);
    auto ring = [&](int r, int s) { return base + 1 + static_cast<uint32_t>((r - 1) * segments + (s % segments)); };
    auto emit = [&](uint32_t a, uint32_t b, uint32_t c) {
        const Vector3 pa = verts[a].p, pb = verts[b].p, pc = verts[c].p;
        const Vector3 n = Vector3CrossProduct(Vector3Subtract(pb, pa), Vector3Subtract(pc, pa));
        if (Vector3DotProduct(n, Vector3Subtract(centroid(pa, pb, pc), center)) < 0.0f) std::swap(b, c);
        idx.insert(idx.end(), {a, b, c});
    };
    for (int s = 0; s < segments; s++) {
        emit(base, ring(1, s), ring(1, s + 1));
        emit(south, ring(rings - 1, s + 1), ring(rings - 1, s));
        for (int r = 1; r + 1 < rings; r++) {
            emit(ring(r, s), ring(r + 1, s), ring(r + 1, s + 1));
            emit(ring(r, s), ring(r + 1, s + 1), ring(r, s + 1));
        }
    }
}

void MeshBuilder::torus(const Matrix& m, int major, int minor, float R, float r, Color col)
{
    const Matrix nm = normalMatrix(m);
    const uint32_t base = static_cast<uint32_t>(verts.size());
    for (int i = 0; i < major; i++) {
        const float th = 2.0f * PI * static_cast<float>(i) / static_cast<float>(major);
        for (int j = 0; j < minor; j++) {
            const float ph = 2.0f * PI * static_cast<float>(j) / static_cast<float>(minor);
            const Vector3 n = {std::cos(ph) * std::cos(th), std::sin(ph), std::cos(ph) * std::sin(th)};
            const Vector3 p = {R * std::cos(th) + r * n.x, r * n.y, R * std::sin(th) + r * n.z};
            push(Vector3Transform(p, m), Vector3Normalize(transformDir(nm, n)), col);
        }
    }
    auto id = [&](int i, int j) { return base + static_cast<uint32_t>((i % major) * minor + (j % minor)); };
    auto emit = [&](uint32_t a, uint32_t b, uint32_t c) {
        const Vector3 pa = verts[a].p, pb = verts[b].p, pc = verts[c].p;
        const Vector3 n = Vector3CrossProduct(Vector3Subtract(pb, pa), Vector3Subtract(pc, pa));
        const Vector3 out = Vector3Add(Vector3Add(verts[a].n, verts[b].n), verts[c].n);
        if (Vector3DotProduct(n, out) < 0.0f) std::swap(b, c);
        idx.insert(idx.end(), {a, b, c});
    };
    for (int i = 0; i < major; i++)
        for (int j = 0; j < minor; j++) {
            emit(id(i, j), id(i + 1, j), id(i + 1, j + 1));
            emit(id(i, j), id(i + 1, j + 1), id(i, j + 1));
        }
}

void MeshBuilder::rock(const Matrix& m, uint32_t seed, float jitter, Color a, Color b)
{
    const float t = (1.0f + std::sqrt(5.0f)) * 0.5f;
    std::vector<Vector3> v = {{-1, t, 0}, {1, t, 0}, {-1, -t, 0}, {1, -t, 0}, {0, -1, t}, {0, 1, t},
                              {0, -1, -t}, {0, 1, -t}, {t, 0, -1}, {t, 0, 1}, {-t, 0, -1}, {-t, 0, 1}};
    std::vector<std::array<int, 3>> f = {{0, 11, 5}, {0, 5, 1}, {0, 1, 7}, {0, 7, 10}, {0, 10, 11},
                                         {1, 5, 9}, {5, 11, 4}, {11, 10, 2}, {10, 7, 6}, {7, 1, 8},
                                         {3, 9, 4}, {3, 4, 2}, {3, 2, 6}, {3, 6, 8}, {3, 8, 9},
                                         {4, 9, 5}, {2, 4, 11}, {6, 2, 10}, {8, 6, 7}, {9, 8, 1}};
    std::map<std::pair<int, int>, int> mids;
    auto mid = [&](int i, int j) {
        const auto key = std::make_pair(std::min(i, j), std::max(i, j));
        auto it = mids.find(key);
        if (it != mids.end()) return it->second;
        v.push_back(Vector3Scale(Vector3Add(v[static_cast<size_t>(i)], v[static_cast<size_t>(j)]), 0.5f));
        const int id = static_cast<int>(v.size() - 1);
        mids[key] = id;
        return id;
    };
    std::vector<std::array<int, 3>> f2;
    for (const auto& tr : f) {
        const int ab = mid(tr[0], tr[1]), bc = mid(tr[1], tr[2]), ca = mid(tr[2], tr[0]);
        f2.push_back({tr[0], ab, ca});
        f2.push_back({tr[1], bc, ab});
        f2.push_back({tr[2], ca, bc});
        f2.push_back({ab, bc, ca});
    }
    Rng rng(seed);
    for (Vector3& p : v) p = Vector3Scale(Vector3Normalize(p), 1.0f + jitter * rng.range(-1.0f, 1.0f));
    const Vector3 center = Vector3Transform({0, 0, 0}, m);
    for (const auto& tr : f2) {
        const Vector3 p0 = Vector3Transform(v[static_cast<size_t>(tr[0])], m);
        const Vector3 p1 = Vector3Transform(v[static_cast<size_t>(tr[1])], m);
        const Vector3 p2 = Vector3Transform(v[static_cast<size_t>(tr[2])], m);
        const Vector3 c = centroid(p0, p1, p2);
        const Vector3 dir = Vector3Normalize(Vector3Subtract(c, center));
        Color col = mixColor(a, b, rng.uniform());
        if (dir.y > 0.55f) col = mixColor(col, b, 0.5f);  // lighter tops read as chunky
        tri(p0, p1, p2, col, Vector3Subtract(c, center));
    }
}

void MeshBuilder::append(const MeshBuilder& other, const Matrix& m)
{
    const Matrix nm = normalMatrix(m);
    const uint32_t base = static_cast<uint32_t>(verts.size());
    for (const Vtx& vtx : other.verts)
        verts.push_back({Vector3Transform(vtx.p, m), Vector3Normalize(transformDir(nm, vtx.n)), vtx.c});
    for (uint32_t i : other.idx) idx.push_back(base + i);
}

Matrix trs(Vector3 t, float yaw, Vector3 s)
{
    return MatrixMultiply(MatrixMultiply(MatrixScale(s.x, s.y, s.z), MatrixRotateY(yaw)), MatrixTranslate(t.x, t.y, t.z));
}

Matrix trsq(Vector3 t, Quaternion q, Vector3 s)
{
    return MatrixMultiply(MatrixMultiply(MatrixScale(s.x, s.y, s.z), QuaternionToMatrix(q)), MatrixTranslate(t.x, t.y, t.z));
}

Matrix alongSegment(Vector3 a, Vector3 b, float r)
{
    const Vector3 y = Vector3Subtract(b, a);
    const Vector3 yn = Vector3Normalize(y);
    const Vector3 ref = std::fabs(yn.y) < 0.9f ? Vector3{0, 1, 0} : Vector3{1, 0, 0};
    const Vector3 x = Vector3Scale(Vector3Normalize(Vector3CrossProduct(yn, ref)), r);
    const Vector3 z = Vector3Scale(Vector3Normalize(Vector3CrossProduct(x, yn)), r);
    Matrix m = MatrixIdentity();
    m.m0 = x.x; m.m1 = x.y; m.m2 = x.z;
    m.m4 = y.x; m.m5 = y.y; m.m6 = y.z;
    m.m8 = z.x; m.m9 = z.y; m.m10 = z.z;
    m.m12 = a.x; m.m13 = a.y; m.m14 = a.z;
    return m;
}

std::vector<Mesh> uploadChunked(const MeshBuilder& b)
{
    std::vector<Mesh> out;
    const size_t vcount = b.verts.size();
    std::vector<int> remapChunk(vcount, -1);
    std::vector<uint16_t> remapIndex(vcount, 0);

    std::vector<Vtx> cv;
    std::vector<uint16_t> ci;
    auto flush = [&]() {
        if (ci.empty()) return;
        Mesh mesh{};
        mesh.vertexCount = static_cast<int>(cv.size());
        mesh.triangleCount = static_cast<int>(ci.size() / 3);
        mesh.vertices = static_cast<float*>(MemAlloc(static_cast<unsigned>(cv.size() * 3 * sizeof(float))));
        mesh.normals = static_cast<float*>(MemAlloc(static_cast<unsigned>(cv.size() * 3 * sizeof(float))));
        mesh.colors = static_cast<unsigned char*>(MemAlloc(static_cast<unsigned>(cv.size() * 4)));
        mesh.indices = static_cast<unsigned short*>(MemAlloc(static_cast<unsigned>(ci.size() * sizeof(unsigned short))));
        for (size_t i = 0; i < cv.size(); i++) {
            std::memcpy(mesh.vertices + i * 3, &cv[i].p, sizeof(Vector3));
            std::memcpy(mesh.normals + i * 3, &cv[i].n, sizeof(Vector3));
            std::memcpy(mesh.colors + i * 4, &cv[i].c, 4);
        }
        std::memcpy(mesh.indices, ci.data(), ci.size() * sizeof(unsigned short));
        UploadMesh(&mesh, false);
        out.push_back(mesh);
        cv.clear();
        ci.clear();
    };

    for (size_t t = 0; t + 2 < b.idx.size(); t += 3) {
        // Start a new chunk if this triangle might not fit (worst case: 3 new vertices).
        if (cv.size() + 3 > static_cast<size_t>(kMaxMeshVertices)) flush();
        const int chunk = static_cast<int>(out.size());
        for (int k = 0; k < 3; k++) {
            const uint32_t src = b.idx[t + static_cast<size_t>(k)];
            if (remapChunk[src] != chunk) {
                remapChunk[src] = chunk;
                remapIndex[src] = static_cast<uint16_t>(cv.size());
                cv.push_back(b.verts[src]);
            }
            ci.push_back(remapIndex[src]);
        }
    }
    flush();
    return out;
}

bool toInterleaved16(const MeshBuilder& b, std::vector<Vtx>& verts, std::vector<uint16_t>& idx)
{
    if (b.verts.size() > static_cast<size_t>(kMaxMeshVertices)) return false;
    verts = b.verts;
    idx.resize(b.idx.size());
    for (size_t i = 0; i < b.idx.size(); i++) idx[i] = static_cast<uint16_t>(b.idx[i]);
    return true;
}

Color shade(Color c, float f)
{
    auto ch = [f](unsigned char v) { return static_cast<unsigned char>(std::clamp(static_cast<float>(v) * f, 0.0f, 255.0f)); };
    return {ch(c.r), ch(c.g), ch(c.b), c.a};
}

Color mixColor(Color a, Color b, float t)
{
    auto ch = [t](unsigned char x, unsigned char y) {
        return static_cast<unsigned char>(std::clamp(static_cast<float>(x) + (static_cast<float>(y) - static_cast<float>(x)) * t, 0.0f, 255.0f));
    };
    return {ch(a.r, b.r), ch(a.g, b.g), ch(a.b, b.b), ch(a.a, b.a)};
}

} // namespace r1
