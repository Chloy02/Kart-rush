// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The render list built from the seats' poses: one draw per active seat, in seat order, and never a non-finite pose.
// M3 (Task 10): the kart flags, the entities one tick behind (D17), an arming rocket at its owner's muzzle, and the
// ready loot boxes.
#include "game/render/RenderList.hpp"

#include "core/Pose.hpp"
#include "core/Quat.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/EntityState.hpp"

#include <array>
#include <cmath>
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

bool near(Vec3 a, Vec3 b)
{
    return kr::core::length(a - b) <= 1.0e-4f;
}

// A world whose seats 0 to 3 hold karts at rest, facing +Z, and the matching seat poses.
struct Scene {
    kr::sim::WorldState world = kr::sim::emptyWorld(1);
    Seats seats{};
    Scene()
    {
        world.tick = 500;
        for (int seat = 0; seat < 4; ++seat) {
            kr::sim::KartState& k = world.karts[static_cast<size_t>(seat)];
            k.active = 1;
            k.position = {4.0f * static_cast<float>(seat), 0.6f, 0.0f};
            k.orientation = Quat{};
            k.health = kr::sim::kMaxHealth;
            seats[static_cast<size_t>(seat)] = {true, {k.position, k.orientation}};
        }
    }
    kr::sim::EntityState& add(kr::sim::EntityKind kind, Vec3 position, Vec3 velocity, uint8_t owner = 0)
    {
        kr::sim::EntityState& e = world.entities[world.entityCount++];
        e.kind = kind;
        e.position = position;
        e.velocity = velocity;
        e.ownerSeat = owner;
        e.id = kr::sim::makeEntityId(owner, world.tick, static_cast<uint8_t>(world.entityCount)).value;
        return e;
    }
};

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

TEST_CASE("with the world: the karts as before, with the wreck, shield and spike flags from KartState")
{
    Scene scene;
    scene.world.karts[0].life = kr::sim::LifeState::Wrecked;
    scene.world.karts[1].invulnTicks = 30;
    kr::sim::KartState& spiked = scene.world.karts[2];
    spiked.weapon = static_cast<uint8_t>(kr::sim::WeaponKind::SpikeRing);
    spiked.ammo = 0;
    spiked.weaponCooldown = 200;
    const RenderList list = buildRenderList(scene.seats, scene.world, 1.0f, {});
    REQUIRE(list.karts.size() == 4);
    const std::array<std::array<bool, 3>, 4> want{
        {{true, false, false}, {false, true, false}, {false, false, true}, {false, false, false}}};
    for (size_t i = 0; i < 4; ++i) {
        CAPTURE(i);
        CHECK(list.karts[i].seat == i);
        CHECK(list.karts[i].pose.position.x == scene.seats[i].pose.position.x);
        CHECK(list.karts[i].wrecked == want[i][0]);
        CHECK(list.karts[i].shielded == want[i][1]);
        CHECK(list.karts[i].spiked == want[i][2]);
    }
    CHECK(list.entities.empty());
    CHECK(list.loot.empty());
    CHECK(list.tracers.empty());
    CHECK(list.particles.empty());
}

TEST_CASE("M6: the frozen and Overdrive flags come from KartState, and are off for every other kart")
{
    Scene scene;
    scene.world.karts[1].freezeTicks = 150;
    kr::sim::KartState& overdrive = scene.world.karts[2];
    overdrive.weapon = static_cast<uint8_t>(kr::sim::WeaponKind::Overdrive);
    overdrive.ammo = 0;
    overdrive.weaponCooldown = 299;
    scene.world.karts[3].weapon = static_cast<uint8_t>(kr::sim::WeaponKind::Overdrive); // held, not pressed
    scene.world.karts[3].ammo = 1;
    const RenderList list = buildRenderList(scene.seats, scene.world, 1.0f, {});
    REQUIRE(list.karts.size() == 4);
    for (size_t i = 0; i < 4; ++i) {
        CAPTURE(i);
        CHECK(list.karts[i].frozen == (i == 1));
        CHECK(list.karts[i].overdrive == (i == 2));
    }
    CHECK_FALSE(buildRenderList(scene.seats).karts[1].frozen); // the karts-only list has no state to read
}

TEST_CASE("an entity is drawn one tick behind: alpha 0, 0.5 and 1")
{
    Scene scene;
    const Vec3 at{10.0f, 1.0f, -5.0f}, velocity{30.0f, 0.0f, -12.0f};
    scene.add(kr::sim::EntityKind::Rocket, at, velocity, 3);
    for (const float alpha : {0.0f, 0.5f, 1.0f}) {
        CAPTURE(alpha);
        const RenderList list = buildRenderList(scene.seats, scene.world, alpha, {});
        REQUIRE(list.entities.size() == 1);
        const EntityDraw& e = list.entities[0];
        CHECK(e.kind == kr::sim::EntityKind::Rocket);
        CHECK(e.ownerSeat == 3);
        CHECK_FALSE(e.arming);
        CHECK(near(e.velocity, velocity));
        CHECK(near(e.position, at + velocity * (kr::sim::kDt * (alpha - 1.0f))));
        // A rocket points along its flight.
        CHECK(near(kr::core::rotate(e.rotation, {0.0f, 0.0f, 1.0f}), kr::core::normalized(velocity)));
    }
}

TEST_CASE("a rocket flying straight back points back, and a resting mine is level")
{
    Scene scene;
    scene.add(kr::sim::EntityKind::Rocket, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, -20.0f});
    kr::sim::EntityState& mine = scene.add(kr::sim::EntityKind::Mine, {5.0f, 0.4f, 5.0f}, {});
    mine.flags = kr::sim::kEntityResting;
    const RenderList list = buildRenderList(scene.seats, scene.world, 0.25f, {});
    REQUIRE(list.entities.size() == 2);
    CHECK(near(kr::core::rotate(list.entities[0].rotation, {0.0f, 0.0f, 1.0f}), {0.0f, 0.0f, -1.0f}));
    CHECK(near(list.entities[1].position, {5.0f, 0.4f, 5.0f}));
    CHECK(near(kr::core::rotate(list.entities[1].rotation, {0.0f, 1.0f, 0.0f}), {0.0f, 1.0f, 0.0f}));
}

TEST_CASE("an arming rocket sits at the muzzle of its owner's drawn pose, facing its way")
{
    Scene scene;
    // The owner's drawn pose differs from its predicted state, and faces +X.
    const Quat faceX{0.0f, 0.70710677f, 0.0f, 0.70710677f};
    scene.seats[2].pose = {{7.0f, 0.7f, 1.0f}, faceX};
    kr::sim::EntityState& rocket = scene.add(kr::sim::EntityKind::Rocket, {50.0f, 9.0f, 50.0f}, {3.0f, 0.0f, 0.0f}, 2);
    rocket.flags = kr::sim::kEntityArming;
    rocket.aux = 4;
    kr::sim::KartState drawn = scene.world.karts[2];
    drawn.position = scene.seats[2].pose.position;
    drawn.orientation = faceX;
    for (const float alpha : {0.0f, 1.0f}) {
        const RenderList list = buildRenderList(scene.seats, scene.world, alpha, {});
        REQUIRE(list.entities.size() == 1);
        const EntityDraw& e = list.entities[0];
        CHECK(e.arming);
        CHECK(near(e.position, kr::sim::muzzle(drawn)));
        CHECK(near(e.position, {8.5f, 0.7f, 1.0f}));
        CHECK(near(kr::core::rotate(e.rotation, {0.0f, 0.0f, 1.0f}), {1.0f, 0.0f, 0.0f}));
    }
}

TEST_CASE("only live entities with finite positions are listed")
{
    Scene scene;
    scene.add(kr::sim::EntityKind::Mine, {1.0f, 0.4f, 1.0f}, {});
    scene.add(kr::sim::EntityKind::Mine, {std::numeric_limits<float>::quiet_NaN(), 0.4f, 1.0f}, {});
    scene.add(kr::sim::EntityKind::Rocket, {2.0f, 1.0f, 2.0f}, {0.0f, 0.0f, 10.0f});
    // An arming rocket whose owner holds no kart has no muzzle to ride.
    scene.add(kr::sim::EntityKind::Rocket, {2.0f, 1.0f, 2.0f}, {}, 6).flags = kr::sim::kEntityArming;
    // Past entityCount: never read.
    scene.world.entities[10].kind = kr::sim::EntityKind::Mine;
    const RenderList list = buildRenderList(scene.seats, scene.world, 1.0f, {});
    REQUIRE(list.entities.size() == 2);
    CHECK(list.entities[0].kind == kr::sim::EntityKind::Mine);
    CHECK(list.entities[1].kind == kr::sim::EntityKind::Rocket);
}

TEST_CASE("only ready loot boxes are listed, 0.9 m above their points, turning with the tick")
{
    Scene scene;
    const std::array<Vec3, 4> points{
        {{0.0f, 0.0f, 0.0f}, {6.0f, 0.0f, 0.0f}, {0.0f, 2.0f, 12.0f}, {-6.0f, 0.0f, 0.0f}}};
    scene.world.match.lootReadyTick[1] = scene.world.tick + 100; // taken: ready again later
    scene.world.match.lootReadyTick[2] = scene.world.tick;       // ready again this tick
    const RenderList list = buildRenderList(scene.seats, scene.world, 1.0f, points);
    REQUIRE(list.loot.size() == 3);
    const std::array<size_t, 3> want{0, 2, 3};
    for (size_t i = 0; i < want.size(); ++i) {
        CHECK(list.loot[i].ready);
        CHECK(near(list.loot[i].position, points[want[i]] + Vec3{0.0f, 0.9f, 0.0f}));
        CHECK(std::isfinite(list.loot[i].yawRad));
    }
    ++scene.world.tick;
    const RenderList later = buildRenderList(scene.seats, scene.world, 1.0f, points);
    REQUIRE(later.loot.size() == 3); // box 1 is still out
    CHECK(later.loot[0].yawRad != list.loot[0].yawRad);
    // No points (combat off): no boxes.
    CHECK(buildRenderList(scene.seats, scene.world, 1.0f, {}).loot.empty());
}

} // TEST_SUITE("game/render-list")
