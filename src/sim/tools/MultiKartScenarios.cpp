// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/tools/MultiKartScenarios.hpp"

#include "core/DetMath.hpp"
#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/Phases.hpp"
#include "sim/Simulation.hpp"
#include "sim/WorldState.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace kr::sim {

using core::Vec3;

namespace {

// S1's degrees per radian, as S1 wrote it, so that the figures compare with S1's.
constexpr float kDegreesPerRadian = 57.29578f;
constexpr int8_t kFullThrottle = 127, kFullBrake = -127;
// A kart above top speed needs a boost to hold it: S1 gave the head-ons faster than 20 m/s each 600 ticks of it.
constexpr uint16_t kHeadOnBoostTicks = 600;
constexpr float kHeadOnStartDistance = 15.0f; // from the open area's centre line to each kart, along x
constexpr float kHeadOnZ = 100.0f;
// How much narrower than two radii a pair must be across, with one kart beyond the other, to count as through (see
// HeadOnRun::tunnelled). Far above the 2 mm that karts creeping round each other rest inside each other.
constexpr float kTunnelMargin = 0.05f;
constexpr float kPileUpRadius = 12.0f, kPileUpSpeed = 20.0f;
constexpr float kPileUpResolvedPenetration = 0.02f; // "resolved": every pair overlaps by less than this

// One scenario's simulation, its inputs and the counters of the tick just run. The diagnostics are zeroed before every
// tick, so what a runner reads after it is that tick's own.
struct Scene {
    Scene(std::shared_ptr<const PhysicsWorld> world, const HandlingDef& handling) : sim(std::move(world), handling) {}

    Simulation sim;
    std::array<InputCmd, kMaxKarts> inputs{};
    EventBuffer events;
    StepDiagnostics diag;

    [[nodiscard]] KartState& kart(size_t seat) { return sim.state().karts[seat]; }
    void drive(size_t seat, int8_t throttle) { inputs[seat].throttle = throttle; }
    void tick()
    {
        events.clear();
        diag = StepDiagnostics{};
        sim.advance(inputs, events, &diag);
    }
    // The deepest the chassis sinks into the arena, by the independent measurement that does not remove a mesh's
    // internal edges (the step's own collision does).
    [[nodiscard]] float arenaPenetration(const KartState& k) const
    {
        return sim.physics()->chassisPenetration(k.orientation, k.position);
    }
};

[[nodiscard]] bool isFinite(const KartState& k)
{
    return std::isfinite(k.position.x) && std::isfinite(k.position.y) && std::isfinite(k.position.z) &&
           std::isfinite(k.velocity.x) && std::isfinite(k.velocity.y) && std::isfinite(k.velocity.z) &&
           std::isfinite(k.orientation.x) && std::isfinite(k.orientation.y) && std::isfinite(k.orientation.z) &&
           std::isfinite(k.orientation.w);
}

// The angle between the kart's up and the world's, as S1's tiltDeg but with det::acos, which clamps its argument.
[[nodiscard]] float tiltDegrees(const KartState& k)
{
    const Vec3 up = core::rotate(k.orientation, Vec3{0.0f, 1.0f, 0.0f});
    return core::det::acos(up.y) * kDegreesPerRadian;
}

[[nodiscard]] float speedOf(const KartState& k)
{
    return core::length(k.velocity);
}

[[nodiscard]] float planarSpeedOf(const KartState& k)
{
    return core::length(Vec3{k.velocity.x, 0.0f, k.velocity.z});
}

[[nodiscard]] float planarDistance(Vec3 a, Vec3 b)
{
    return core::length(Vec3{a.x - b.x, 0.0f, a.z - b.z});
}

[[nodiscard, maybe_unused]] bool isPermutation(std::span<const uint8_t, kMaxKarts> seats)
{
    std::array<bool, kMaxKarts> seen{};
    for (const uint8_t seat : seats) {
        if (seat >= kMaxKarts || seen[seat]) {
            return false;
        }
        seen[seat] = true;
    }
    return true;
}

} // namespace

LedgePushRun runLedgePush(std::shared_ptr<const PhysicsWorld> world, const HandlingDef& handling, float speed,
                          bool swapSeats)
{
    const core::ScopedSimFpState fpState;
    Scene scene(std::move(world), handling);
    const float ride = rideHeight(handling);
    LedgePushRun run;
    run.targetSeat = swapSeats ? 1 : 0;
    run.pusherSeat = swapSeats ? 0 : 1;
    // The target is parked side on, 1.5 m from the edge, and the pusher comes at its side from 6 m back.
    const Vec3 targetStart{40.0f, proving::kLedgeTop + ride, proving::kLedgeZ1 - 1.5f};
    const Vec3 pusherStart{40.0f, proving::kLedgeTop + ride, proving::kLedgeZ1 - 1.5f - 6.0f};
    placeKart(scene.kart(run.targetSeat), handling, targetStart, core::kHalfPi, 0.0f);
    placeKart(scene.kart(run.pusherSeat), handling, pusherStart, 0.0f, speed);
    for (int t = 0; t < kLedgePushTicks; ++t) {
        scene.drive(run.targetSeat, 0);
        scene.drive(run.pusherSeat, run.contactTick >= 0 ? kFullBrake : kFullThrottle); // ram, then brake
        scene.tick();
        const KartState& target = scene.kart(run.targetSeat);
        if (run.contactTick < 0 && (target.flags & kBumped) != 0) {
            run.contactTick = t;
        }
        run.targetPeakSpeed = std::max(run.targetPeakSpeed, speedOf(target));
        run.targetMaxTiltDeg = std::max(run.targetMaxTiltDeg, tiltDegrees(target));
        run.flipped = run.flipped || tiltDegrees(target) > 90.0f;
        run.finite = run.finite && isFinite(target) && isFinite(scene.kart(run.pusherSeat));
    }
    const KartState& target = scene.kart(run.targetSeat);
    run.pushDistance = planarDistance(target.position, targetStart);
    run.pushedOff = target.position.y < proving::kLedgeTop * 0.5f + ride && target.position.z > proving::kLedgeZ1;
    run.finalKarts = {target, scene.kart(run.pusherSeat)};
    run.pairCooldown = scene.sim.state().pairCooldown[0][1];
    return run;
}

WallPinRun runWallPin(std::shared_ptr<const PhysicsWorld> world, const HandlingDef& handling, bool railing,
                      bool swapSeats)
{
    const core::ScopedSimFpState fpState;
    Scene scene(std::move(world), handling);
    const float ride = rideHeight(handling);
    const float faceZ = railing ? proving::kBridgeZ0 + proving::kRailThick : proving::kWallFaceZ;
    const float y = (railing ? proving::kBridgeTop : 0.0f) + ride;
    WallPinRun run;
    run.pinnedSeat = swapSeats ? 1 : 0;
    run.pusherSeat = swapSeats ? 0 : 1;
    run.minFaceDistance = 1.0e9f;
    // The parked kart's side is 0.1 m from the face, and the pusher starts 3.4 m behind it, facing the wall.
    const float parkedZ = faceZ + handling.chassisRadius + 0.1f;
    placeKart(scene.kart(run.pinnedSeat), handling, Vec3{60.0f, y, parkedZ}, core::kHalfPi, 0.0f);
    placeKart(scene.kart(run.pusherSeat), handling, Vec3{60.0f, y, parkedZ + 3.4f}, core::kPi, 20.0f);
    for (int t = 0; t < kWallPinTicks; ++t) {
        scene.drive(run.pinnedSeat, 0);
        scene.drive(run.pusherSeat, kFullThrottle);
        scene.tick();
        const KartState& pinned = scene.kart(run.pinnedSeat);
        const KartState& pusher = scene.kart(run.pusherSeat);
        run.pinnedPenetration = std::max(run.pinnedPenetration, scene.arenaPenetration(pinned));
        run.pusherPenetration = std::max(run.pusherPenetration, scene.arenaPenetration(pusher));
        run.maxPairPenetration = std::max(run.maxPairPenetration, scene.diag.maxPairPenetrationAfter);
        run.minFaceDistance = std::min(run.minFaceDistance, pinned.position.z - faceZ);
        run.tunnelled = run.tunnelled || pinned.position.z < faceZ || pusher.position.z < faceZ;
        if (run.contactTick < 0 && (pinned.flags & kBumped) != 0) {
            run.contactTick = t;
        }
        for (const KartState* k : {&pinned, &pusher}) {
            run.maxRise = std::max(run.maxRise, k->position.y - y);
            run.maxTiltDeg = std::max(run.maxTiltDeg, tiltDegrees(*k));
            run.finite = run.finite && isFinite(*k);
        }
    }
    run.finalKarts = {scene.kart(run.pinnedSeat), scene.kart(run.pusherSeat)};
    run.pairCooldown = scene.sim.state().pairCooldown[0][1];
    return run;
}

HeadOnRun runHeadOn(std::shared_ptr<const PhysicsWorld> world, const HandlingDef& handling, float speedEach,
                    float lateralOffset, bool swapSeats)
{
    const core::ScopedSimFpState fpState;
    Scene scene(std::move(world), handling);
    const float ride = rideHeight(handling);
    const uint16_t boost = speedEach > handling.topSpeed ? kHeadOnBoostTicks : uint16_t{0};
    HeadOnRun run;
    run.seatFromMinusX = swapSeats ? 1 : 0;
    run.seatFromPlusX = swapSeats ? 0 : 1;
    placeKart(scene.kart(run.seatFromMinusX), handling,
              Vec3{proving::kOpenX - kHeadOnStartDistance, ride, kHeadOnZ + 0.5f * lateralOffset}, core::kHalfPi,
              speedEach, boost);
    placeKart(scene.kart(run.seatFromPlusX), handling,
              Vec3{proving::kOpenX + kHeadOnStartDistance, ride, kHeadOnZ - 0.5f * lateralOffset}, -core::kHalfPi,
              speedEach, boost);
    for (int t = 0; t < kHeadOnTicks; ++t) {
        scene.drive(run.seatFromMinusX, kFullThrottle);
        scene.drive(run.seatFromPlusX, kFullThrottle);
        scene.tick();
        const KartState& a = scene.kart(run.seatFromMinusX);
        const KartState& b = scene.kart(run.seatFromPlusX);
        // Past each other along x, while their lines are close enough to have met. Karts that bounce and then creep
        // round each other under throttle end up beside each other resting separationSlop (2 mm) inside each other,
        // and are not through; the margin keeps them from counting.
        if (b.position.x - a.position.x < 0.0f &&
            std::fabs(b.position.z - a.position.z) < 2.0f * handling.chassisRadius - kTunnelMargin) {
            run.tunnelled = true;
        }
        run.maxPairPenetration = std::max(run.maxPairPenetration, scene.diag.maxPairPenetrationAfter);
        run.tunnelFixes += static_cast<int>(scene.diag.tunnelFixes);
        run.bumps += static_cast<int>(scene.diag.bumps);
        if (run.contactTick < 0 && scene.diag.kartContacts > 0) {
            run.contactTick = t;
            run.contactKarts = {a, b};
        }
        if (run.contactTick >= 0) {
            run.maxSpeedAfter = std::max({run.maxSpeedAfter, speedOf(a), speedOf(b)});
        }
        run.finite = run.finite && isFinite(a) && isFinite(b);
    }
    run.finalKarts = {scene.kart(run.seatFromMinusX), scene.kart(run.seatFromPlusX)};
    run.pairCooldown = scene.sim.state().pairCooldown[0][1];
    return run;
}

PileUpRun runPileUp(std::shared_ptr<const PhysicsWorld> world, const HandlingDef& handling, bool holdThrottle,
                    std::span<const uint8_t, kMaxKarts> seatOfIdentity)
{
    assert(isPermutation(seatOfIdentity));
    const core::ScopedSimFpState fpState;
    Scene scene(std::move(world), handling);
    const float ride = rideHeight(handling);
    for (size_t id = 0; id < kMaxKarts; ++id) {
        const float angle = static_cast<float>(id) * (core::kTwoPi / static_cast<float>(kMaxKarts)) +
                            0.12f * static_cast<float>(id % 3);
        float s = 0.0f;
        float c = 0.0f;
        core::det::sinCos(angle, s, c);
        placeKart(scene.kart(seatOfIdentity[id]), handling,
                  Vec3{proving::kOpenX + kPileUpRadius * s, ride, kPileUpRadius * c}, angle + core::kPi, kPileUpSpeed);
    }
    PileUpRun run;
    std::array<float, kPileUpTicks> penetration{};
    for (int t = 0; t < kPileUpTicks; ++t) {
        for (size_t seat = 0; seat < kMaxKarts; ++seat) {
            scene.drive(seat, (holdThrottle || run.firstContact < 0) ? kFullThrottle : int8_t{0});
        }
        scene.tick();
        penetration[static_cast<size_t>(t)] = scene.diag.maxPairPenetrationAfter;
        if (run.firstContact < 0 && scene.diag.kartContacts > 0) {
            run.firstContact = t;
        }
        for (size_t seat = 0; seat < kMaxKarts; ++seat) {
            const KartState& k = scene.kart(seat);
            run.finite = run.finite && isFinite(k);
            if (run.firstContact >= 0) {
                run.maxSpeedAfter = std::max(run.maxSpeedAfter, speedOf(k));
                run.maxPlanarSpeedAfter = std::max(run.maxPlanarSpeedAfter, planarSpeedOf(k));
                run.maxRise = std::max(run.maxRise, k.position.y - ride);
            }
        }
    }
    if (run.firstContact >= 0) {
        // The start of the run of resolved ticks that reaches the end: a pair that comes apart and meets again is not
        // resolved until the last time.
        int resolved = kPileUpTicks;
        for (int t = kPileUpTicks - 1; t >= run.firstContact; --t) {
            if (penetration[static_cast<size_t>(t)] >= kPileUpResolvedPenetration) {
                break;
            }
            resolved = t;
        }
        run.resolveSeconds = static_cast<float>(resolved - run.firstContact) / static_cast<float>(kTickHz);
    }
    run.finalPairPenetration = penetration[kPileUpTicks - 1];
    run.finalKarts = scene.sim.state().karts;
    run.pairCooldown = scene.sim.state().pairCooldown;
    return run;
}

} // namespace kr::sim
