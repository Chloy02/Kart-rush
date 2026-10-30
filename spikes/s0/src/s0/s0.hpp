// Spike S0 shared declarations. Plain data only: no Jolt, Recast or ENet types here,
// so each library stays inside its own translation unit.
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace s0 {

// 64-bit FNV-1a over an explicit little-endian byte stream.
struct Fnv1a64 {
    uint64_t h = 0xcbf29ce484222325ull;
    void byte(uint8_t b) { h ^= b; h *= 0x100000001b3ull; }
    void u32(uint32_t v) { for (int i = 0; i < 4; ++i) byte(uint8_t(v >> (8 * i))); }
    void u64(uint64_t v) { for (int i = 0; i < 8; ++i) byte(uint8_t(v >> (8 * i))); }
    void f32(float f) { u32(std::bit_cast<uint32_t>(f)); }
    void bytes(const void* p, size_t n) {
        const auto* b = static_cast<const uint8_t*>(p);
        for (size_t i = 0; i < n; ++i) byte(b[i]);
    }
};

// splitmix64; floats are built from 24-bit integers with exact operations only.
struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed) {}
    uint64_t next() {
        uint64_t z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    float unit() { return float(uint32_t(next() >> 40)) * (1.0f / 16777216.0f); }  // [0,1)
    float range(float lo, float hi) { return lo + (hi - lo) * unit(); }
};

// Terrain triangles: cross(v1 - v0, v2 - v0) points up (+Y) for every triangle.
struct TriMesh {
    std::vector<float> verts;   // x, y, z triples
    std::vector<int> tris;      // three vertex indices per triangle
    int vertexCount() const { return int(verts.size() / 3); }
    int triangleCount() const { return int(tris.size() / 3); }
};

// A static box obstacle; rotations are built inside Jolt (its own deterministic sin/cos).
struct BoxDesc {
    float pos[3];
    float halfExtent[3];
    float yaw;    // radians about +Y
    float tilt;   // radians about +X
};

TriMesh makeTerrain(int cellsPerSide, float cellSize);
std::vector<BoxDesc> makeBoxes(int count);
uint64_t hashTerrain(const TriMesh& mesh);

int runJoltCheck(const TriMesh& mesh, const std::vector<BoxDesc>& boxes, const char* dumpPath);
int runNavCheck(const TriMesh& mesh);
int runNetCheck();

}  // namespace s0
