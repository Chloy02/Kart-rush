// Spike S1 - shared helpers: MXCSR pinning, deterministic maths, fixed-point accumulation, hashing.
#pragma once

#include <Jolt/Jolt.h>
#include <Jolt/Math/Quat.h>
#include <Jolt/Math/Trigonometry.h>
#include <Jolt/Math/Vec3.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <xmmintrin.h>

namespace s1 {

using JPH::Quat;
using JPH::Vec3;

constexpr int kTickHz = 60;
constexpr float kDt = 1.0f / 60.0f;

// ---- ADR-002 rule 4: pinned floating-point state ------------------------------------------
// Round-to-nearest (RC=00), FTZ (bit 15) and DAZ (bit 6) ON, all exceptions masked (bits 7-12).
constexpr uint32_t kMxcsr = 0x1F80u | 0x8000u | 0x0040u;
inline void pinFloatingPoint()
{
    _mm_setcsr(kMxcsr);
    if ((_mm_getcsr() & ~0x3Fu) != kMxcsr) { // low 6 bits are sticky exception flags
        std::fprintf(stderr, "FATAL: MXCSR not pinned\n");
        std::abort();
    }
}

#define S1_CHECK(cond, msg)                                                                   \
    do {                                                                                      \
        if (!(cond)) {                                                                        \
            std::fprintf(stderr, "CHECK FAILED %s:%d: %s (%s)\n", __FILE__, __LINE__, msg, #cond); \
            std::abort();                                                                     \
        }                                                                                     \
    } while (0)

// ---- Deterministic maths whitelist: + - * /, sqrt, min/max/abs/floor and Jolt's polynomial trig.
inline float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }
inline float absf(float x) { return x < 0.0f ? -x : x; }
inline float signf(float x) { return x < 0.0f ? -1.0f : 1.0f; }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline float sqrtf_det(float x) { return JPH::Sqrt(x); }

// Piecewise-linear lookup over (x, y) pairs sorted by x; clamps at the ends.
template <int N>
inline float curve(const float (&xs)[N], const float (&ys)[N], float x)
{
    if (x <= xs[0]) return ys[0];
    for (int i = 1; i < N; ++i)
        if (x <= xs[i]) return lerpf(ys[i - 1], ys[i], (x - xs[i - 1]) / (xs[i] - xs[i - 1]));
    return ys[N - 1];
}

// Plain float triples <-> Jolt SIMD vectors (state never stores Vec3: its 4th lane is not plain data).
inline Vec3 V(const float (&a)[3]) { return Vec3(a[0], a[1], a[2]); }
inline void store(float (&a)[3], Vec3 v) { a[0] = v.GetX(); a[1] = v.GetY(); a[2] = v.GetZ(); }
inline Quat Q(const float (&a)[4]) { return Quat(a[0], a[1], a[2], a[3]); }
inline void store(float (&a)[4], Quat q) { a[0] = q.GetX(); a[1] = q.GetY(); a[2] = q.GetZ(); a[3] = q.GetW(); }

inline Vec3 horiz(Vec3 v) { return Vec3(v.GetX(), 0.0f, v.GetZ()); }

// ---- Order-independent accumulation (integer addition is associative) ---------------------
// Used for Jacobi kart-vs-kart sums so the result never depends on kart id order.
constexpr float kFixScale = 4294967296.0f;          // 2^32
constexpr float kFixInv = 1.0f / 4294967296.0f;     // exact power of two
struct FixAcc3 {
    int64_t x = 0, y = 0, z = 0;
    void add(Vec3 v)
    {
        x += (int64_t)(v.GetX() * kFixScale);
        y += (int64_t)(v.GetY() * kFixScale);
        z += (int64_t)(v.GetZ() * kFixScale);
    }
    bool zero() const { return x == 0 && y == 0 && z == 0; }
    Vec3 get() const { return Vec3((float)x * kFixInv, (float)y * kFixInv, (float)z * kFixInv); }
};

// ---- Hashing of serialised bytes (FNV-1a 64) ---------------------------------------------
inline uint64_t fnv1a(const void* data, size_t n, uint64_t h = 1469598103934665603ull)
{
    const uint8_t* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

// Fixed-capacity little-endian byte writer/reader (no heap).
struct ByteWriter {
    uint8_t* buf;
    size_t cap;
    size_t n = 0;
    void bytes(const void* p, size_t len)
    {
        S1_CHECK(n + len <= cap, "ByteWriter overflow");
        std::memcpy(buf + n, p, len);
        n += len;
    }
    void u8(uint8_t v) { bytes(&v, 1); }
    void u16(uint16_t v) { bytes(&v, 2); }
    void i16(int16_t v) { bytes(&v, 2); }
    void u32(uint32_t v) { bytes(&v, 4); }
    void i32(int32_t v) { bytes(&v, 4); }
    void f32(float v) { bytes(&v, 4); }
};
struct ByteReader {
    const uint8_t* buf;
    size_t n;
    size_t pos = 0;
    void bytes(void* p, size_t len)
    {
        S1_CHECK(pos + len <= n, "ByteReader underflow");
        std::memcpy(p, buf + pos, len);
        pos += len;
    }
    uint8_t u8() { uint8_t v; bytes(&v, 1); return v; }
    uint16_t u16() { uint16_t v; bytes(&v, 2); return v; }
    int16_t i16() { int16_t v; bytes(&v, 2); return v; }
    uint32_t u32() { uint32_t v; bytes(&v, 4); return v; }
    int32_t i32() { int32_t v; bytes(&v, 4); return v; }
    float f32() { float v; bytes(&v, 4); return v; }
};

} // namespace s1
