// Deterministic procedural terrain: only + - * / on floats built from small integers,
// so the input triangles are bit-identical on every IEEE-754 platform (no libm).
#include "s0.hpp"

namespace s0 {

namespace {

struct Bump { float cx, cz, invR2, amp; };

float bumpHeight(const std::vector<Bump>& bumps, float x, float z) {
    float h = 0.04f * x;  // gentle overall ramp
    for (const Bump& b : bumps) {
        const float dx = x - b.cx, dz = z - b.cz;
        const float t = (dx * dx + dz * dz) * b.invR2;
        if (t < 1.0f) {
            const float u = 1.0f - t;
            h += b.amp * u * u;
        }
    }
    return h;
}

}  // namespace

TriMesh makeTerrain(int cellsPerSide, float cellSize) {
    Rng rng(0x5A0C0FFEEull);
    std::vector<Bump> bumps;
    for (int k = 0; k < 8; ++k) {
        Bump b;
        b.cx = rng.range(-45.0f, 45.0f);
        b.cz = rng.range(-45.0f, 45.0f);
        const float r = rng.range(8.0f, 25.0f);
        b.invR2 = 1.0f / (r * r);
        b.amp = rng.range(-4.0f, 6.0f);
        bumps.push_back(b);
    }

    TriMesh m;
    const int n = cellsPerSide + 1;
    const float half = 0.5f * float(cellsPerSide) * cellSize;
    m.verts.reserve(size_t(n) * n * 3);
    for (int j = 0; j < n; ++j) {
        for (int i = 0; i < n; ++i) {
            const float x = float(i) * cellSize - half;
            const float z = float(j) * cellSize - half;
            const float jitter = rng.range(-0.05f, 0.05f);
            m.verts.push_back(x);
            m.verts.push_back(bumpHeight(bumps, x, z) + jitter);
            m.verts.push_back(z);
        }
    }
    m.tris.reserve(size_t(cellsPerSide) * cellsPerSide * 6);
    for (int j = 0; j < cellsPerSide; ++j) {
        for (int i = 0; i < cellsPerSide; ++i) {
            const int a = j * n + i, b = a + 1, c = a + n, d = c + 1;
            // (a, c, b) and (b, c, d): normals point to +Y.
            m.tris.insert(m.tris.end(), {a, c, b, b, c, d});
        }
    }
    return m;
}

std::vector<BoxDesc> makeBoxes(int count) {
    Rng rng(0xB0C5ull);
    std::vector<BoxDesc> boxes;
    for (int k = 0; k < count; ++k) {
        BoxDesc b;
        b.pos[0] = rng.range(-40.0f, 40.0f);
        b.pos[1] = rng.range(0.0f, 6.0f);
        b.pos[2] = rng.range(-40.0f, 40.0f);
        for (float& e : b.halfExtent) e = 0.5f + 0.25f * float(rng.next() % 11);  // 0.5 .. 3.0
        b.yaw = rng.range(0.0f, 3.0f);
        b.tilt = (k % 3 == 2) ? rng.range(-0.6f, 0.6f) : 0.0f;
        boxes.push_back(b);
    }
    return boxes;
}

uint64_t hashTerrain(const TriMesh& mesh) {
    Fnv1a64 f;
    for (float v : mesh.verts) f.f32(v);
    for (int i : mesh.tris) f.u32(uint32_t(i));
    return f.h;
}

}  // namespace s0
