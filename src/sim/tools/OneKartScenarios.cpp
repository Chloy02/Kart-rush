// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/tools/OneKartScenarios.hpp"

#include "core/DetMath.hpp"
#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/WorldState.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace kr::sim {

namespace {

using core::Vec3;
using namespace proving;

constexpr uint8_t kAnyWheel = kWheel0 | kWheel1 | kWheel2 | kWheel3;
constexpr uint16_t kBoostTicks = 600; // S1 starts every run above top speed with a 10 s boost
constexpr float kRadToDeg = 57.29578f;

[[nodiscard]] bool finiteKart(const KartState& k)
{
    return std::isfinite(k.position.x) && std::isfinite(k.position.y) && std::isfinite(k.position.z) &&
           std::isfinite(k.velocity.x) && std::isfinite(k.velocity.y) && std::isfinite(k.velocity.z) &&
           std::isfinite(k.orientation.x) && std::isfinite(k.orientation.y) && std::isfinite(k.orientation.z) &&
           std::isfinite(k.orientation.w);
}

[[nodiscard]] float speedOf(const KartState& k)
{
    return core::length(k.velocity);
}

// S1's `fmax(prev - v, 0) / max(prev, 1e-3)`: the fraction of the speed that one tick took away.
[[nodiscard]] float dropFraction(float before, float after)
{
    return (before - after) / std::max(before, 1e-3f);
}

// One kart in seat 0 of a simulation of its own, driven through Simulation::advance as the server and the client run
// it (S1's Harness: setInput, then tick). It holds the floating-point guard for its lifetime, because
// chassisPenetration is a hot-path query that asserts the simulation's MXCSR, and because its figures then come out the
// same whatever the caller's MXCSR was. The seat's input stays what drive() last set, as S1's does.
class OneKart {
  public:
    // Places the kart at `position` facing `yawRad`, at `speed` along its heading, with a boost if asked.
    OneKart(const std::shared_ptr<const PhysicsWorld>& world, const HandlingDef& h, Vec3 position, float yawRad,
            float speed, uint16_t boostTicks = 0)
        : world_(world), simulation_(world, h)
    {
        placeKart(simulation_.state().karts[0], h, position, yawRad, speed, boostTicks);
        spawn_ = kart().position;
        float s = 0.0f, c = 0.0f;
        core::det::sinCos(yawRad, s, c);
        heading_ = {s, 0.0f, c};
    }

    // Full throttle is 1 and full lock is 1, as a fraction, truncated toward zero into the input byte (S1's setInput).
    void drive(float throttle, float steer)
    {
        inputs_[0].throttle = static_cast<int8_t>(throttle * 127.0f);
        inputs_[0].steer = static_cast<int8_t>(steer * 127.0f);
    }

    void tick()
    {
        events_.clear();
        simulation_.advance(inputs_, events_);
    }

    [[nodiscard]] const KartState& kart() const { return simulation_.state().karts[0]; }
    // The deepest the chassis overlaps any triangle, measured apart from the sweep's own queries (PhysicsWorld).
    [[nodiscard]] float penetration() const { return world_->chassisPenetration(kart().orientation, kart().position); }
    // From the kart's own spawn along its own heading: not a distance, which an empty slot at the origin can satisfy.
    [[nodiscard]] float movedAlong() const { return core::dot(kart().position - spawn_, heading_); }
    // A live kart: the seat is occupied and the kart is Driving.
    [[nodiscard]] bool active() const { return kart().active == 1 && kart().life == LifeState::Driving; }

  private:
    const core::ScopedSimFpState fpState_;
    std::shared_ptr<const PhysicsWorld> world_;
    Simulation simulation_;
    EventBuffer events_;
    std::array<InputCmd, kMaxKarts> inputs_{};
    Vec3 spawn_, heading_;
};

} // namespace

float tiltDeg(const KartState& k)
{
    const core::ScopedSimFpState fpState;
    const Vec3 up = core::rotate(k.orientation, {0.0f, 1.0f, 0.0f});
    return core::det::acos(up.y) * kRadToDeg;
}

RampRun runRamp(const std::shared_ptr<const PhysicsWorld>& world, const HandlingDef& h, int rampIndex, float speed)
{
    RampRun rr;
    if (rampIndex < 0 || rampIndex >= static_cast<int>(kRampZ.size())) {
        return rr; // no such ramp: the defaults fail every criterion
    }
    const float ride = rideHeight(h);
    OneKart kart(world, h, {kRampX0 - 30.0f, ride, kRampZ[static_cast<std::size_t>(rampIndex)]}, core::kHalfPi, speed,
                 speed > h.topSpeed ? kBoostTicks : 0);
    kart.drive(1.0f, 0.0f);

    const float lipX = kRampX0 + kRampLen;
    int lipTick = -1, landTick = -1;
    float prevV = speed;
    for (int t = 0; t < 420; ++t) {
        kart.tick();
        const KartState& ks = kart.kart();
        rr.finite = rr.finite && finiteKart(ks);
        const float x = ks.position.x, v = speedOf(ks);
        rr.maxPen = std::max(rr.maxPen, kart.penetration());
        if (x < kRampX0 - 1.0f) {
            rr.vEntry = v;
        }
        if (x >= kRampX0 - 1.0f && x <= lipX && lipTick < 0) {
            rr.vMinRamp = std::min(rr.vMinRamp, v);
            rr.worstTickDrop = std::max(rr.worstTickDrop, dropFraction(prevV, v));
        }
        if (lipTick < 0 && x > lipX) {
            lipTick = t;
            rr.vLip = v;
            rr.reachedLip = true;
        }
        if (lipTick >= 0 && landTick < 0) {
            rr.maxTiltAir = std::max(rr.maxTiltAir, tiltDeg(ks));
            if (t > lipTick + 3 && (ks.flags & kAnyWheel) != 0) {
                landTick = t;
                rr.landed = true;
                rr.airTime = static_cast<float>(t - lipTick) / 60.0f;
                rr.jumpDist = x - lipX;
            }
        }
        if (landTick >= 0 && t == landTick + 60) {
            rr.vAfterLand = v;
        }
        prevV = v;
        if (landTick >= 0 && t > landTick + 90) {
            rr.finalTilt = tiltDeg(ks);
            break;
        }
    }
    rr.movedAlong = kart.movedAlong();
    rr.active = kart.active();
    return rr;
}

SeamRun runSeamLane(const std::shared_ptr<const PhysicsWorld>& world, const HandlingDef& h, float laneZ)
{
    SeamRun sr;
    const float ride = rideHeight(h);
    bool allActive = true;
    const auto noteRun = [&](const OneKart& kart) {
        allActive = allActive && kart.active();
        sr.movedAlong = std::min(sr.movedAlong, kart.movedAlong());
    };
    { // full throttle at top speed across the strip
        OneKart kart(world, h, {-40.0f, ride, laneZ}, core::kHalfPi, 20.0f);
        kart.drive(1.0f, 0.0f);
        float prev = 20.0f;
        for (int t = 0; t < 400 && kart.kart().position.x < 78.0f; ++t) {
            kart.tick();
            const KartState& ks = kart.kart();
            const float v = speedOf(ks);
            if (ks.position.x > 2.0f) {
                sr.minV = std::min(sr.minV, v);
                sr.worstTickDrop = std::max(sr.worstTickDrop, dropFraction(prev, v));
            }
            prev = v;
            sr.maxPen = std::max(sr.maxPen, kart.penetration());
        }
        noteRun(kart);
    }
    { // coasting from 20 m/s: the speed on crossing x = 35
        OneKart kart(world, h, {-2.0f, ride, laneZ}, core::kHalfPi, 20.0f);
        for (int t = 0; t < 600; ++t) {
            kart.tick();
            if (kart.kart().position.x >= 35.0f) {
                sr.coastV = speedOf(kart.kart());
                break;
            }
        }
        noteRun(kart);
    }
    { // landing on the strip from 1.5 m at 20 m/s (the chassis touches first), coasting: the speed at x = 50
        OneKart kart(world, h, {8.0f, ride + 1.5f, laneZ}, core::kHalfPi, 20.0f);
        for (int t = 0; t < 600; ++t) {
            kart.tick();
            sr.maxPen = std::max(sr.maxPen, kart.penetration());
            if (kart.kart().position.x >= 50.0f) {
                sr.landV = speedOf(kart.kart());
                break;
            }
        }
        noteRun(kart);
    }
    sr.active = allActive;
    return sr;
}

BridgeRun runBridge(const std::shared_ptr<const PhysicsWorld>& world, const HandlingDef& h)
{
    BridgeRun br;
    const float ride = rideHeight(h);
    const float deckRide = kBridgeTop + ride;
    // S1's 25 m/s is above the default top speed, so the runs start boosted; with a higher top speed they would not
    // need it, as the ramp and the wall runs decide too.
    constexpr float kSpeed = 25.0f;
    const uint16_t boost = kSpeed > h.topSpeed ? kBoostTicks : 0;
    bool allActive = true;
    const auto noteRun = [&](const OneKart& kart) {
        allActive = allActive && kart.active();
        br.movedAlong = std::min(br.movedAlong, kart.movedAlong());
    };
    { // (a) on the deck at 25 m/s with a slalom that leans on the kBridgeZ0 railing only (z = -43)
        OneKart kart(world, h, {kBridgeX0 + 2.0f, deckRide, -40.0f}, core::kHalfPi, kSpeed, boost);
        for (int t = 0; t < 300; ++t) {
            kart.drive(1.0f, 0.8f * core::det::sin(static_cast<float>(t) * 2.0f * core::kPi / 60.0f * 0.7f));
            kart.tick();
            const KartState& ks = kart.kart();
            br.finite = br.finite && finiteKart(ks);
            if (ks.position.x > kBridgeX1 - 1.0f) {
                break;
            }
            br.minDeckClear = std::min(br.minDeckClear, ks.position.y - deckRide);
            br.maxDeckRise = std::max(br.maxDeckRise, ks.position.y - deckRide);
            br.maxTilt = std::max(br.maxTilt, tiltDeg(ks));
            br.insideRails = br.insideRails && ks.position.z > kBridgeZ0 && ks.position.z < kBridgeZ1;
            if ((ks.flags & kWallContact) != 0) {
                ++br.railContactTicks;
            }
            br.maxPen = std::max(br.maxPen, kart.penetration());
        }
        noteRun(kart);
    }
    { // (b) the road under the bridge at 25 m/s: it must stay on the lower level
        OneKart kart(world, h, {kBridgeX0 - 15.0f, ride, -40.0f}, core::kHalfPi, kSpeed, boost);
        kart.drive(1.0f, 0.0f);
        for (int t = 0; t < 240 && kart.kart().position.x < kBridgeX1 + 5.0f; ++t) {
            kart.tick();
            br.maxUnderY = std::max(br.maxUnderY, kart.kart().position.y - ride);
            br.maxPen = std::max(br.maxPen, kart.penetration());
        }
        noteRun(kart);
    }
    { // (c) dropping 4 m onto the deck at 25 m/s
        OneKart kart(world, h, {kBridgeX0 + 4.0f, deckRide + 4.0f, -40.0f}, core::kHalfPi, kSpeed, boost);
        kart.drive(1.0f, 0.0f);
        for (int t = 0; t < 240 && kart.kart().position.x < kBridgeX1 - 1.0f; ++t) {
            kart.tick();
            br.dropMinClear = std::min(br.dropMinClear, kart.kart().position.y - deckRide);
            br.maxPen = std::max(br.maxPen, kart.penetration());
        }
        noteRun(kart);
    }
    br.active = allActive;
    return br;
}

DropRun runDrop(const std::shared_ptr<const PhysicsWorld>& world, const HandlingDef& h, float heightM)
{
    constexpr int kTicks = 240;
    DropRun r;
    const float rest = rideHeight(h);
    OneKart kart(world, h, {kOpenX, rest + heightM, -40.0f}, 0.0f, 0.0f);
    std::array<float, kTicks> ys{}, vys{};
    for (int t = 0; t < kTicks; ++t) {
        kart.tick();
        const KartState& ks = kart.kart();
        ys[static_cast<std::size_t>(t)] = ks.position.y;
        vys[static_cast<std::size_t>(t)] = ks.velocity.y;
        if (r.touchdown < 0 && (ks.flags & kAnyWheel) != 0) {
            r.touchdown = t;
        }
        if ((ks.flags & kChassisGround) != 0) {
            r.chassisHit = true;
        }
        r.maxPen = std::max(r.maxPen, kart.penetration());
    }
    r.active = kart.active();
    if (r.touchdown < 0) {
        return r;
    }
    const float restY = ys[kTicks - 1];
    int firstUp = kTicks;
    for (int t = r.touchdown; t < kTicks; ++t) {
        if (vys[static_cast<std::size_t>(t)] >= 0.0f) {
            firstUp = t;
            break;
        }
    }
    for (int t = firstUp; t < kTicks; ++t) {
        r.bounce = std::max(r.bounce, ys[static_cast<std::size_t>(t)] - restY);
    }
    int settled = kTicks;
    for (int t = kTicks - 1; t >= r.touchdown; --t) {
        if (std::fabs(ys[static_cast<std::size_t>(t)] - restY) < 0.02f &&
            std::fabs(vys[static_cast<std::size_t>(t)]) < 0.1f) {
            settled = t;
        } else {
            break;
        }
    }
    r.settle = static_cast<float>(settled - r.touchdown) / 60.0f;
    return r;
}

WallRun runWallRun(const std::shared_ptr<const PhysicsWorld>& world, const HandlingDef& h, float faceZ, float speed,
                   float angleDeg)
{
    WallRun wr;
    const float ride = rideHeight(h);
    const float a = angleDeg * core::kPi / 180.0f;
    const Vec3 dir{core::det::cos(a), 0.0f, -core::det::sin(a)};
    OneKart kart(world, h, {0.0f, ride, faceZ + 6.0f}, core::det::atan2(dir.x, dir.z), speed,
                 speed > h.topSpeed ? kBoostTicks : 0);
    kart.drive(1.0f, 0.0f);

    int contact = -1;
    float prev = 0.0f;
    for (int t = 0; t < 180; ++t) {
        kart.tick();
        const KartState& ks = kart.kart();
        wr.maxPen = std::max(wr.maxPen, kart.penetration());
        if (ks.position.z < faceZ) {
            wr.tunnelled = true;
        }
        wr.maxRise = std::max(wr.maxRise, ks.position.y - ride);
        wr.maxTilt = std::max(wr.maxTilt, tiltDeg(ks));
        const float vt = ks.velocity.x;
        if (contact < 0 && (ks.flags & kWallContact) != 0) {
            contact = t;
            wr.vtIn = prev > 0.0f ? prev : vt;
            wr.touched = true;
        }
        if (contact >= 0 && t <= contact + 30) {
            wr.minVt = std::min(wr.minVt, vt);
            wr.worstTickDrop = std::max(wr.worstTickDrop, dropFraction(prev, vt));
        }
        if (contact >= 0 && t == contact + 30) {
            wr.vtOut = vt;
        }
        prev = vt;
    }
    wr.movedAlong = kart.movedAlong();
    wr.active = kart.active();
    return wr;
}

CornerRun runInsideCorner(const std::shared_ptr<const PhysicsWorld>& world, const HandlingDef& h)
{
    CornerRun cr;
    const float ride = rideHeight(h);
    const float a = 30.0f * core::kPi / 180.0f;
    const Vec3 dir{core::det::cos(a), 0.0f, -core::det::sin(a)};
    OneKart kart(world, h, {kCornerX - 14.0f, ride, kWallFaceZ + 6.0f}, core::det::atan2(dir.x, dir.z), 20.0f);

    Vec3 atStop;
    for (int t = 0; t < 240; ++t) {
        kart.drive(t < 120 ? 1.0f : -1.0f, 0.0f);
        kart.tick();
        const KartState& ks = kart.kart();
        cr.maxPen = std::max(cr.maxPen, kart.penetration());
        cr.maxRise = std::max(cr.maxRise, ks.position.y - ride);
        if (ks.position.x > kCornerX || ks.position.z < kWallFaceZ) {
            cr.through = true;
        }
        if (t == 119) {
            atStop = ks.position;
            cr.movedAlong = kart.movedAlong();
        }
    }
    cr.backedOut = core::length(kart.kart().position - atStop);
    cr.gapX = kCornerX - atStop.x;
    cr.gapZ = atStop.z - kWallFaceZ;
    cr.active = kart.active();
    return cr;
}

namespace {

constexpr float kMaxPenetration = 0.02f; // m, every scenario's
constexpr float kMaxRise = 0.3f;         // m, above the kart's ride height
constexpr float kMaxTilt = 30.0f;        // degrees, on the bridge and along walls
constexpr float kMaxLoss = 0.05f;        // a seam's or a wall seam's, as a fraction
// The progress floors, from the kart's own spawn along its heading: see the header.
constexpr float kRampMoved = 36.0f, kSeamMoved = 37.0f, kBridgeMoved = 75.0f, kWallMoved = 30.0f, kCornerMoved = 10.0f;

// A seam run whose three figures were all measured: the kart was driven, and each run got where its figure is read.
[[nodiscard]] bool measured(const SeamRun& r)
{
    return r.active && r.movedAlong >= kSeamMoved && r.coastV > 0.0f && r.landV > 0.0f && r.minV < 1e8f;
}

} // namespace

bool passes(const RampRun& r)
{
    return r.active && r.movedAlong >= kRampMoved && r.finite && r.reachedLip && r.landed && r.finalTilt < 10.0f &&
           r.maxPen < kMaxPenetration && r.vAfterLand > 10.0f && r.worstTickDrop < 0.25f;
}

SeamLoss seamLoss(const SeamRun& control, const SeamRun& lane)
{
    return {(control.minV - lane.minV) / control.minV, (control.coastV - lane.coastV) / control.coastV,
            (control.landV - lane.landV) / control.landV};
}

bool seamPasses(const SeamRun& control, const SeamRun& lane)
{
    if (!measured(control) || !measured(lane)) {
        return false;
    }
    const SeamLoss loss = seamLoss(control, lane);
    return loss.throttle < kMaxLoss && loss.coast < kMaxLoss && loss.landing < kMaxLoss &&
           lane.maxPen < kMaxPenetration;
}

bool passes(const BridgeRun& b)
{
    return b.active && b.movedAlong >= kBridgeMoved && b.finite && b.minDeckClear > -0.25f && b.insideRails &&
           b.maxUnderY < kMaxRise && b.dropMinClear > -0.25f && b.maxPen < kMaxPenetration &&
           b.maxDeckRise < kMaxRise && b.maxTilt < kMaxTilt;
}

bool passes(const DropRun& withAssist)
{
    return withAssist.active && withAssist.touchdown > 0 && withAssist.settle <= 0.5f && withAssist.bounce < 0.2f &&
           withAssist.maxPen < kMaxPenetration;
}

bool assistMatters(const DropRun& withAssist, const DropRun& withoutAssist)
{
    return withAssist.active && withAssist.touchdown > 0 && withoutAssist.active && withoutAssist.touchdown > 0 &&
           withoutAssist.bounce >= 0.3f && withAssist.bounce < withoutAssist.bounce;
}

bool passes(const WallRun& w)
{
    const bool slides = w.touched && w.minVt > 0.6f * w.vtIn;
    return w.active && w.movedAlong >= kWallMoved && slides && w.maxPen < kMaxPenetration && !w.tunnelled &&
           w.maxRise < kMaxRise && w.maxTilt < kMaxTilt;
}

float snagLoss(const WallRun& box, const WallRun& other)
{
    return (box.minVt - other.minVt) / box.minVt;
}

bool snagPasses(const WallRun& box, const WallRun& other)
{
    // Both runs must have driven and touched the wall: an `other` that never did leaves minVt at its default, which
    // would read as a negative loss.
    const auto measuredRun = [](const WallRun& w) {
        return w.active && w.movedAlong >= kWallMoved && w.touched && w.minVt > 0.0f && w.minVt < 1e8f;
    };
    return measuredRun(box) && measuredRun(other) && snagLoss(box, other) < kMaxLoss;
}

bool passes(const CornerRun& c)
{
    return c.active && c.movedAlong >= kCornerMoved && c.maxPen < kMaxPenetration && !c.through && c.backedOut > 3.0f &&
           c.maxRise < kMaxRise;
}

} // namespace kr::sim
