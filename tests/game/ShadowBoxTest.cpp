// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/render/ShadowBox.hpp"

#include <array>
#include <cmath>
#include <doctest/doctest.h>

using kr::core::Vec3;
using kr::game::CameraView;
using kr::game::fitShadowBox;
using kr::game::ShadowBox;
using kr::game::shadowFocus;
using kr::game::toLightSpace;

namespace {

// Proving Grounds' size, about 400 x 440 m (D11), and R1's sun.
constexpr Vec3 kArenaMin{-200.0f, -4.0f, -220.0f};
constexpr Vec3 kArenaMax{200.0f, 26.0f, 220.0f};
constexpr Vec3 kSun{0.55f, -1.0f, 0.35f};
constexpr int kMapSize = 2048;
constexpr float kHalf = kr::game::kShadowBoxM / 2.0f;

// A chase camera (D13's offsets) behind a kart heading along `forward` at `kart`.
CameraView chaseView(Vec3 kart, Vec3 forward)
{
    CameraView view;
    view.eye = kart - forward * 5.5f + Vec3{0.0f, 2.2f, 0.0f};
    view.target = kart + forward * 2.0f + Vec3{0.0f, 1.0f, 0.0f};
    return view;
}

// The i-th of n views along a figure of eight over the arena, with small steps of a few to a few dozen texels.
CameraView curveView(int i, int n)
{
    const double t = 2.0 * 3.141592653589793 * i / n;
    const Vec3 kart{static_cast<float>(150.0 * std::sin(t)), static_cast<float>(2.0 + std::sin(3.0 * t)),
                    static_cast<float>(90.0 * std::sin(2.0 * t))};
    const Vec3 forward = kr::core::normalized(
        Vec3{static_cast<float>(150.0 * std::cos(t)), 0.0f, static_cast<float>(180.0 * std::cos(2.0 * t))});
    return chaseView(kart, forward);
}

// b is a whole number of texels.
bool wholeTexels(float b, float texel)
{
    const double k = static_cast<double>(b) / static_cast<double>(texel);
    return std::abs(k - std::round(k)) < 1e-3;
}

// A move of `moved` texels, when the focus moved by `d`, is floor(d) or ceil(d) texels.
bool snappedMove(double moved, double d)
{
    return std::abs(moved - std::floor(d)) < 1e-3 || std::abs(moved - std::ceil(d)) < 1e-3;
}

bool finite(Vec3 v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

std::array<Vec3, 8> corners(Vec3 lo, Vec3 hi)
{
    std::array<Vec3, 8> c{};
    for (int i = 0; i < 8; ++i) {
        c[i] = {(i & 1) != 0 ? hi.x : lo.x, (i & 2) != 0 ? hi.y : lo.y, (i & 4) != 0 ? hi.z : lo.z};
    }
    return c;
}

} // namespace

TEST_SUITE("game/shadow-box") {
TEST_CASE("the light space is raylib's MatrixLookAt, with depth in front of the eye")
{
    // A sun travelling along -Z over a cube of side 20 at the origin: the eye is a diagonal (sqrt 1200) up +Z.
    const ShadowBox box = fitShadowBox({0.0f, 0.0f, -1.0f}, {-10.0f, -10.0f, -10.0f}, {10.0f, 10.0f, 10.0f},
                                       chaseView({}, {1.0f, 0.0f, 0.0f}), kMapSize);
    const float diagonal = std::sqrt(1200.0f);
    CHECK(box.target == Vec3{});
    CHECK(box.eye.z == doctest::Approx(diagonal));
    CHECK(box.up == Vec3{0.0f, 1.0f, 0.0f});
    const Vec3 p = toLightSpace(box, {1.0f, 2.0f, 3.0f});
    CHECK(p.x == doctest::Approx(1.0f));
    CHECK(p.y == doctest::Approx(2.0f));
    CHECK(p.z == doctest::Approx(diagonal - 3.0f));
    CHECK(box.texelM == kr::game::kShadowBoxM / kMapSize);
}

TEST_CASE("the focus is the camera's target, 40 m further along its horizontal forward")
{
    CameraView view;
    view.eye = {3.0f, 9.0f, 1.0f};
    view.target = {3.0f, 4.0f, 11.0f}; // looking down at +Z
    const Vec3 focus = shadowFocus(view);
    CHECK(focus.x == doctest::Approx(3.0f));
    CHECK(focus.y == doctest::Approx(4.0f));
    CHECK(focus.z == doctest::Approx(51.0f));
    view.eye = {3.0f, 9.0f, 11.0f}; // straight down: no horizontal forward, so the target itself
    CHECK(shadowFocus(view) == view.target);
}

TEST_CASE("the box is 120 m square, centred on the focus snapped down to a whole texel")
{
    const CameraView view = chaseView({37.3f, 1.0f, -81.9f}, kr::core::normalized(Vec3{0.3f, 0.0f, 1.0f}));
    const ShadowBox box = fitShadowBox(kSun, kArenaMin, kArenaMax, view, kMapSize);
    const Vec3 focus = toLightSpace(box, shadowFocus(view));
    CHECK(box.right - box.left == doctest::Approx(kr::game::kShadowBoxM));
    CHECK(box.top - box.bottom == doctest::Approx(kr::game::kShadowBoxM));
    // So the box holds the focus +- the half size, short by less than a texel on the far side.
    CHECK(box.left <= focus.x - kHalf);
    CHECK(box.left > focus.x - kHalf - box.texelM);
    CHECK(box.bottom <= focus.y - kHalf);
    CHECK(box.bottom > focus.y - kHalf - box.texelM);
    CHECK(box.right > focus.x + kHalf - box.texelM);
    CHECK(box.top > focus.y + kHalf - box.texelM);
}

TEST_CASE("along a drive, the light never moves and the box moves only in whole texels")
{
    constexpr int kSteps = 1000;
    const ShadowBox first = fitShadowBox(kSun, kArenaMin, kArenaMax, curveView(0, kSteps), kMapSize);
    ShadowBox previous = first;
    Vec3 previousFocus = toLightSpace(first, shadowFocus(curveView(0, kSteps)));
    int moves = 0;
    for (int i = 1; i <= kSteps; ++i) {
        CAPTURE(i);
        const CameraView view = curveView(i, kSteps);
        const ShadowBox box = fitShadowBox(kSun, kArenaMin, kArenaMax, view, kMapSize);
        REQUIRE(box.eye == first.eye);
        REQUIRE(box.target == first.target);
        REQUIRE(box.up == first.up);
        REQUIRE(box.nearM == first.nearM);
        REQUIRE(box.farM == first.farM);
        for (const float b : {box.left, box.right, box.bottom, box.top}) {
            REQUIRE(wholeTexels(b, box.texelM));
        }
        const Vec3 focus = toLightSpace(box, shadowFocus(view));
        // In texels, from a to b.
        const auto texels = [&box](float a, float b) {
            return (static_cast<double>(b) - static_cast<double>(a)) / static_cast<double>(box.texelM);
        };
        const double dx = texels(previousFocus.x, focus.x);
        const double dy = texels(previousFocus.y, focus.y);
        REQUIRE(snappedMove(texels(previous.left, box.left), dx));
        REQUIRE(snappedMove(texels(previous.right, box.right), dx));
        REQUIRE(snappedMove(texels(previous.bottom, box.bottom), dy));
        REQUIRE(snappedMove(texels(previous.top, box.top), dy));
        moves += box.left != previous.left || box.bottom != previous.bottom ? 1 : 0;
        previous = box;
        previousFocus = focus;
    }
    CHECK(moves > kSteps / 2); // the box did follow the camera
}

TEST_CASE("the depth range covers the arena's bounds, with the margin")
{
    const ShadowBox box = fitShadowBox(kSun, kArenaMin, kArenaMax, curveView(0, 8), kMapSize);
    CHECK(box.nearM > 0.0f);
    float nearest = 1e9f;
    float farthest = -1e9f;
    for (const Vec3 corner : corners(kArenaMin, kArenaMax)) {
        const float depth = toLightSpace(box, corner).z;
        nearest = std::fmin(nearest, depth);
        farthest = std::fmax(farthest, depth);
    }
    CHECK(box.nearM == doctest::Approx(nearest - kr::game::kShadowDepthMarginM));
    CHECK(box.farM == doctest::Approx(farthest + kr::game::kShadowDepthMarginM));
}

TEST_CASE("a vertical sun gives no NaN")
{
    for (const Vec3 sun : {Vec3{0.0f, -1.0f, 0.0f}, Vec3{0.0f, -3.0f, 0.0f}, Vec3{0.05f, -1.0f, 0.0f}}) {
        CAPTURE(sun.x);
        CAPTURE(sun.y);
        const CameraView view = curveView(3, 8);
        const ShadowBox box = fitShadowBox(sun, kArenaMin, kArenaMax, view, kMapSize);
        CHECK(box.up == Vec3{0.0f, 0.0f, 1.0f});
        CHECK(finite(box.eye));
        CHECK(finite(box.target));
        for (const float f : {box.left, box.right, box.bottom, box.top, box.nearM, box.farM}) {
            CHECK(std::isfinite(f));
        }
        CHECK(finite(toLightSpace(box, shadowFocus(view))));
        CHECK(box.farM > box.nearM);
    }
}
} // TEST_SUITE("game/shadow-box")
