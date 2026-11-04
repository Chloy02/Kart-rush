// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Pose.hpp"

#include "support/MathTestSupport.hpp"

#include <cmath>
#include <cstdint>
#include <doctest/doctest.h>

using namespace kr::core;
using namespace kr::test;

namespace {

constexpr int kRandomCases = 100;

// Positions and points are drawn from [-5, 5): the tolerances below are absolute, and float
// rounding grows with magnitude, so this keeps the errors (a few 1e-6) well inside them. A wrong
// formula (a sign, an order) is off by order 1, so a small domain loses no discrimination.
constexpr float kRange = 5.0f;

// A small linear congruential generator (Numerical Recipes constants), local to this file so the
// test does not depend on core's RNG. uint32_t arithmetic wraps by definition, so there is no
// signed-overflow UB for UBSan to find, and the sequence is the same on every platform.
class Lcg {
  public:
    explicit Lcg(uint32_t seed) : state_(seed) {}

    // Uniform in [-1, 1), from the top 24 bits (the best bits of an LCG): exact in float.
    float nextSigned()
    {
        state_ = state_ * 1664525u + 1013904223u;
        return static_cast<float>(state_ >> 8) * (1.0f / 8388608.0f) - 1.0f;
    }

  private:
    uint32_t state_;
};

Vec3 randomVec(Lcg& rng)
{
    const float x = rng.nextSigned() * kRange;
    const float y = rng.nextSigned() * kRange;
    const float z = rng.nextSigned() * kRange;
    return {x, y, z};
}

// A unit quaternion, normalised here with plain sqrt so that this test does not rely on the
// normalized() that QuatTest covers.
Quat randomUnitQuat(Lcg& rng)
{
    const float x = rng.nextSigned();
    const float y = rng.nextSigned();
    const float z = rng.nextSigned();
    const float w = rng.nextSigned();
    const float len = std::sqrt(x * x + y * y + z * z + w * w);
    return {x / len, y / len, z / len, w / len};
}

Pose randomPose(Lcg& rng)
{
    const Vec3 position = randomVec(rng);
    const Quat rotation = randomUnitQuat(rng);
    return {position, rotation};
}

// The largest componentwise difference; NaN if either side has a NaN in a compared place.
float maxAbsDiff(Vec3 a, Vec3 b)
{
    return std::fmax(std::fabs(a.x - b.x), std::fmax(std::fabs(a.y - b.y), std::fabs(a.z - b.z)));
}

} // namespace

// Compile-time checks: if a function loses its constexpr, the build stops here.
static_assert(apply(Pose{Vec3{10, 20, 30}, Quat{0, 1, 0, 0}}, Vec3{1, 2, 3}) == Vec3{9, 22, 27});
static_assert(inverse(Pose{}).position == Vec3{});

TEST_SUITE("core/pose") {
TEST_CASE("a default Pose is the identity")
{
    const Vec3 p{1.5f, -2.5f, 3.5f};
    CHECK(apply(Pose{}, p) == p);
}

TEST_CASE("apply rotates, then translates")
{
    // A half turn about +Y maps {1,2,3} to {-1,2,-3}; translating first would give {-11,22,-33}.
    const Pose pose{Vec3{10, 20, 30}, Quat{0, 1, 0, 0}};
    CHECK(apply(pose, Vec3{1, 2, 3}) == Vec3{9, 22, 27});
}

TEST_CASE("apply with a pure translation or a pure rotation")
{
    CHECK(apply(Pose{Vec3{1, 2, 3}, Quat{}}, Vec3{10, 20, 30}) == Vec3{11, 22, 33});
    CHECK(apply(Pose{Vec3{}, Quat{0, 1, 0, 0}}, Vec3{1, 2, 3}) == Vec3{-1, 2, -3});
}

TEST_CASE("compose applies the child first, then the parent (exact case)")
{
    const Pose parent{Vec3{1, 1, 1}, Quat{0, 1, 0, 0}}; // half turn about Y, then +{1,1,1}
    const Pose child{Vec3{2, 2, 2}, Quat{1, 0, 0, 0}};  // half turn about X, then +{2,2,2}
    const Vec3 p{1, 2, 3};

    // child:  {1,2,3} -> {1,-2,-3} -> {3,0,-1};  parent: -> {-3,0,1} -> {-2,1,2}
    CHECK(apply(parent, apply(child, p)) == Vec3{-2, 1, 2});
    CHECK(apply(compose(parent, child), p) == Vec3{-2, 1, 2});

    // The other way round (parent first) is a different pose: a swapped compose fails here.
    CHECK(apply(compose(child, parent), p) == Vec3{2, -1, 4});
}

TEST_CASE("compose(a, b) applied to p equals apply(a, apply(b, p))")
{
    Lcg rng(7);
    float worst = 0.0f;
    for (int i = 0; i < kRandomCases; ++i) {
        const Pose a = randomPose(rng);
        const Pose b = randomPose(rng);
        const Vec3 p = randomVec(rng);
        const Vec3 viaCompose = apply(compose(a, b), p);
        const Vec3 viaNested = apply(a, apply(b, p));
        // Not bit-exact: the two forms round differently. Close, though.
        CHECK_MESSAGE(nearlyEqual(viaCompose, viaNested, 1e-5f), "case ", i, ": compose gave ", viaCompose,
                      ", nested apply gave ", viaNested);
        worst = std::fmax(worst, maxAbsDiff(viaCompose, viaNested));
    }
    MESSAGE("worst error over ", kRandomCases, " cases: ", worst); // shown with --success
}

TEST_CASE("composing with the identity changes nothing")
{
    const Pose pose{Vec3{10, 20, 30}, Quat{0, 1, 0, 0}};
    const Pose onRight = compose(pose, Pose{});
    const Pose onLeft = compose(Pose{}, pose);
    CHECK(onRight.position == pose.position);
    CHECK(sameComponents(onRight.rotation, pose.rotation));
    CHECK(onLeft.position == pose.position);
    CHECK(sameComponents(onLeft.rotation, pose.rotation));
}

TEST_CASE("inverse of a half turn plus translation (exact case)")
{
    const Pose pose{Vec3{10, 20, 30}, Quat{0, 1, 0, 0}};
    const Pose inv = inverse(pose);
    CHECK(inv.position == Vec3{10, -20, 30});
    CHECK(sameComponents(inv.rotation, Quat{0, -1, 0, 0}));
    CHECK(apply(inv, apply(pose, Vec3{1, 2, 3})) == Vec3{1, 2, 3});
}

TEST_CASE("apply(inverse(pose), apply(pose, p)) returns p for 100 random poses")
{
    Lcg rng(12345);
    float worst = 0.0f;
    for (int i = 0; i < kRandomCases; ++i) {
        const Pose pose = randomPose(rng);
        const Vec3 p = randomVec(rng);
        const Vec3 back = apply(inverse(pose), apply(pose, p));
        CHECK_MESSAGE(nearlyEqual(back, p, 1e-5f), "case ", i, ": got ", back, ", expected ", p);
        worst = std::fmax(worst, maxAbsDiff(back, p));
    }
    MESSAGE("worst error over ", kRandomCases, " cases: ", worst); // shown with --success
}

TEST_CASE("a pose composed with its inverse is the identity")
{
    Lcg rng(99);
    for (int i = 0; i < kRandomCases; ++i) {
        const Pose pose = randomPose(rng);
        const Pose id = compose(pose, inverse(pose));
        CHECK_MESSAGE(nearlyEqual(id.position, Vec3{}, 1e-5f), "case ", i, ": position ", id.position);
        CHECK_MESSAGE(nearlyEqual(id.rotation, Quat{}, 1e-6f), "case ", i, ": rotation ", id.rotation);
    }
}

TEST_CASE("apply propagates NaN instead of hiding it")
{
    CHECK(hasNaN(apply(Pose{Vec3{kNaN, 0, 0}, Quat{}}, Vec3{1, 2, 3})));
    CHECK(hasNaN(apply(Pose{Vec3{}, Quat{kNaN, 0, 0, 1}}, Vec3{1, 2, 3})));
    CHECK(hasNaN(apply(Pose{}, Vec3{1, kNaN, 3})));
}
} // TEST_SUITE("core/pose")
