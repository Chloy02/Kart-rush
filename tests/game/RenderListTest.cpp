// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The render list built from the seats' poses: one draw per active seat, in seat order, and never a non-finite pose.
#include "game/render/RenderList.hpp"

#include "core/Pose.hpp"
#include "sim/SimTypes.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <limits>

using namespace kr::game;
using kr::core::Pose;
using kr::core::Quat;
using kr::core::Vec3;

namespace {

using Seats = std::array<SeatPose, kr::sim::kMaxKarts>;

// A pose that differs from seat to seat, in every component.
Pose poseOf(int seat)
{
    const auto s = static_cast<float>(seat);
    return {{1.5f + s, -2.25f * s, 100.0f - s}, {0.1f * s, 0.2f, -0.3f, 0.9f}};
}

} // namespace

TEST_SUITE("game/render-list") {

TEST_CASE("inactive seats are skipped, and the draws keep seat order")
{
    Seats seats{};
    for (const int seat : {6, 1, 3}) {
        seats[static_cast<size_t>(seat)] = {true, poseOf(seat)};
    }
    const RenderList list = buildRenderList(seats);
    REQUIRE(list.karts.size() == 3);
    CHECK(list.karts[0].seat == 1);
    CHECK(list.karts[1].seat == 3);
    CHECK(list.karts[2].seat == 6);
}

TEST_CASE("poses are copied exactly")
{
    Seats seats{};
    seats[2] = {true, poseOf(2)};
    const RenderList list = buildRenderList(seats);
    REQUIRE(list.karts.size() == 1);
    const Pose& got = list.karts[0].pose;
    const Pose want = poseOf(2);
    CHECK(got.position.x == want.position.x);
    CHECK(got.position.y == want.position.y);
    CHECK(got.position.z == want.position.z);
    CHECK(got.rotation.x == want.rotation.x);
    CHECK(got.rotation.y == want.rotation.y);
    CHECK(got.rotation.z == want.rotation.z);
    CHECK(got.rotation.w == want.rotation.w);
}

TEST_CASE("a pose with a non-finite component is dropped, the others kept")
{
    constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
    constexpr float kInf = std::numeric_limits<float>::infinity();
    Seats seats{};
    for (int seat = 0; seat < kr::sim::kMaxKarts; ++seat) {
        seats[static_cast<size_t>(seat)] = {true, poseOf(seat)};
    }
    seats[1].pose.position.y = kNan;
    seats[4].pose.rotation.w = kNan;
    seats[6].pose.position.x = -kInf;
    const RenderList list = buildRenderList(seats);
    REQUIRE(list.karts.size() == 5);
    const std::array<uint8_t, 5> want{0, 2, 3, 5, 7};
    for (size_t i = 0; i < want.size(); ++i) {
        CHECK(list.karts[i].seat == want[i]);
    }
}

TEST_CASE("all 8 seats active give 8 draws, and none gives none")
{
    Seats seats{};
    CHECK(buildRenderList(seats).karts.empty());
    for (int seat = 0; seat < kr::sim::kMaxKarts; ++seat) {
        seats[static_cast<size_t>(seat)] = {true, poseOf(seat)};
    }
    const RenderList list = buildRenderList(seats);
    REQUIRE(list.karts.size() == kr::sim::kMaxKarts);
    for (size_t i = 0; i < list.karts.size(); ++i) {
        CHECK(list.karts[i].seat == i);
        CHECK(list.karts[i].pose.position.x == poseOf(static_cast<int>(i)).position.x);
    }
}

} // TEST_SUITE("game/render-list")
