// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Driving (M4 D8, D9). Every geometric quantity is taken on the planned pose: the input decided now runs 12 ticks from
// now, where plannedPose puts the kart. The speed it will have then is predicted from the throttles already committed
// for the ticks between (review I2), so the speed control does not keep asking for 12 more ticks of what it no longer
// wants. Pure pursuit proper: near the aim, the pursuit point runs on along the next leg (aim -> then), so the kart
// turns into a corner before reaching it. Only + - * / and sqrt: no libm (the maths gate covers kr_bots).
#include "bots/BotDrive.hpp"

#include "core/MathUtil.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

namespace kr::bots {

namespace {

using core::Vec3;

// D8's numbers. Task 6 may retune them.
constexpr float kLookaheadPerSpeed = 0.6f, kLookaheadMin = 5.0f, kLookaheadMax = 16.0f; // s, m, m
constexpr float kEdgeNear = 3.0f, kEdgeLookahead = 6.0f, kEdgeSpeed = 10.0f;            // m, m, m/s
constexpr float kMinSpeed = 5.0f;      // m/s: the speed control never plans slower
constexpr float kAimBehindCos = -0.3f; // an aim more than 107 degrees off the forward is behind
constexpr float kReverseRange = 8.0f;  // m: behind and this close, it is reversed to
constexpr float kReverseLeave = 12.0f; // m: ... until it is this far, or no longer behind (cos > 0)
constexpr float kReverseSpeed = 5.0f;  // m/s
constexpr float kUTurnDoneCos = 0.5f;  // a U-turn ends with the aim within 60 degrees
constexpr float kUTurnSpeed = 8.0f;    // m/s: D8's "throttle <= 64", as a speed (D9 has no throttle 64)
constexpr float kStuckSpeed = 1.0f;    // m/s, planar
// World ticks slow (Task 6: D8 said 45; wedged on a kart, 0.75 s plus the plan delay broke D15's 5 s), then plan
// ticks of recovery.
constexpr uint16_t kStuckTicks = 30, kRecoverTicks = 40;
constexpr uint16_t kAgainWithin = 180, kAgainTicks = 60; // a second stuck this soon reverses straight, this long
// Task 6 (review C1). The speed control also keeps the kart slow enough for its steering lock to drive the turn it
// needs, down to kLockFloor (above the stuck detector's 1 m/s). An aim inside the circle full lock drives at that
// floor gets Back, until it is in reach by kReachMargin, or for kBackTicks plan ticks.
constexpr float kLockFloor = 2.0f; // m/s
constexpr float kReachMargin = 1.3f;
constexpr uint8_t kBackTicks = 45;

// D9: the steer levels and their hysteresis.
constexpr std::array<int8_t, 9> kSteerLevels = {-127, -96, -64, -32, 0, 32, 64, 96, 127};
constexpr float kSteerStep = 32.0f; // the levels' spacing, in 127ths of full lock
// Steps: the last level stands until the wanted value is this far from it. D9 says 0.6, but then a wanted value
// wobbling +-0.05 (0.2 steps) on a boundary flips on every call; above 0.7 it holds.
constexpr float kSteerHold = 0.75f;

// The speed control's bands, m/s: brake when the plan tick's speed is over the cap by more than kBrakeOver, coast when
// over it at all, drive when under it by more than kDriveUnder, and otherwise hold.
constexpr float kBrakeOver = 1.5f, kDriveUnder = 0.5f;

// The drive's own constants, which HandlingDef does not hold (sim/kart/KartDrive.cpp: kBrakeSwitchSpeed,
// kReverseAccelFraction). shortcut: copied, not shared (P10 keeps bots out of the sim's internals); update both if the
// handling model changes.
constexpr float kBrakeSwitchSpeed = 0.5f, kReverseAccelFraction = 0.6f;

constexpr float kInf = std::numeric_limits<float>::infinity();

[[nodiscard]] float signOf(float x)
{
    return x < 0.0f ? -1.0f : 1.0f;
}

// The forward speed after one tick of `throttle` on flat ground: the sim's drive (KartDrive.cpp's driveOnGround) and
// its quadratic drag, without the boost (bots have none in M4) and the slopes.
[[nodiscard]] float nextSpeed(float v, int8_t throttle, const sim::HandlingDef& h)
{
    const float t = static_cast<float>(throttle) / 127.0f;
    float a = 0.0f;
    if (t > 0.0f) {
        if (v < -kBrakeSwitchSpeed) {
            a = h.brakeDecel * t;
        } else if (v < h.topSpeed) {
            const float r = v / h.topSpeed;
            a = t * (h.accel0 * (1.0f - r * r) + h.dragCoeff * v * v);
        }
    } else if (t < 0.0f) {
        const float reverseTop = h.reverseFrac * h.topSpeed;
        if (v > kBrakeSwitchSpeed) {
            a = h.brakeDecel * t;
        } else if (v > -reverseTop) {
            const float r = v / reverseTop;
            a = t * (kReverseAccelFraction * h.accel0 * (1.0f - r * r) + h.dragCoeff * v * v);
        }
    } else {
        a = -signOf(v) * std::min(std::fabs(v) / sim::kDt, h.coastDecel);
    }
    v += a * sim::kDt;
    return v - v * (std::fabs(v) * h.dragCoeff * sim::kDt);
}

// The speed at the plan tick: today's, run through the throttles already committed for the ticks before it.
[[nodiscard]] float predictedSpeed(float v, const DriveMemory& m, const sim::HandlingDef& h)
{
    const std::size_t n = m.throttles.size();
    for (std::size_t i = n - m.outputs; i < n; ++i) {
        v = nextSpeed(v, m.throttles[(m.nextSlot + i) % n], h);
    }
    return v;
}

// The turn radius at full lock for |speed| (the handling's table, piecewise linear and clamped, as the sim reads it).
[[nodiscard]] float lockRadius(const sim::HandlingDef& h, float speed)
{
    const auto& xs = h.steerSpeeds;
    const auto& ys = h.steerRadius;
    if (speed <= xs.front()) {
        return ys.front();
    }
    for (std::size_t i = 1; i < xs.size(); ++i) {
        if (speed <= xs[i]) {
            return core::lerp(ys[i - 1], ys[i], (speed - xs[i - 1]) / (xs[i] - xs[i - 1]));
        }
    }
    return ys.back();
}

// The inverse (Task 6): the fastest |speed| at which full lock still drives a turn of `radius`; above it the kart
// cannot turn that tight at all, whatever the grip. +inf beyond the table.
[[nodiscard]] float lockSpeed(const sim::HandlingDef& h, float radius)
{
    const auto& xs = h.steerSpeeds;
    const auto& ys = h.steerRadius;
    if (radius <= ys.front()) {
        return xs.front();
    }
    for (std::size_t i = 1; i < ys.size(); ++i) {
        if (radius <= ys[i]) {
            return core::lerp(xs[i - 1], xs[i], (radius - ys[i - 1]) / (ys[i] - ys[i - 1]));
        }
    }
    return kInf;
}

// The throttle that holds speed v under cap: 127, 0 or -127, held inside the band.
[[nodiscard]] int8_t speedThrottle(float v, float cap, int8_t last)
{
    const float over = v - cap;
    if (over > kBrakeOver) {
        return -127;
    }
    if (over > 0.0f) {
        return 0;
    }
    if (over < -kDriveUnder) {
        return 127;
    }
    return last < 0 ? int8_t{0} : last;
}

// The radius of the turn at `aim` from the leg `from` -> aim onto aim -> `then`: the arc tangent to both legs, as far
// from the corner as the shorter leg. d tan(theta / 2) without trigonometry: tan(theta / 2) = sin / (1 + cos).
[[nodiscard]] float cornerRadius(Vec3 from, Vec3 aim, Vec3 then)
{
    const Vec3 in{aim.x - from.x, 0.0f, aim.z - from.z};
    const Vec3 out{then.x - aim.x, 0.0f, then.z - aim.z};
    const float a = core::length(in), b = core::length(out);
    if (a < 1e-3f || b < 1e-3f) {
        return kInf;
    }
    const float c = core::dot(in, out) / (a * b);
    const float s = std::fabs(in.x * out.z - in.z * out.x) / (a * b);
    if (1.0f + c < 1e-6f) {
        return 0.0f; // straight back
    }
    return s < 1e-6f ? kInf : std::min(a, b) * (1.0f + c) / s;
}

} // namespace

float lookahead(float speed, float edgeDistance)
{
    const float l = core::clamp(kLookaheadPerSpeed * speed, kLookaheadMin, kLookaheadMax);
    return edgeDistance < kEdgeNear ? std::min(l, kEdgeLookahead) : l;
}

int8_t coarseSteer(float wanted, int8_t last)
{
    const float w = core::clamp(wanted, -1.0f, 1.0f) * 127.0f;
    const bool lastIsLevel = std::find(kSteerLevels.begin(), kSteerLevels.end(), last) != kSteerLevels.end();
    if (lastIsLevel && std::fabs(w - static_cast<float>(last)) < kSteerHold * kSteerStep) {
        return last;
    }
    int8_t nearest = kSteerLevels.front();
    for (const int8_t level : kSteerLevels) {
        if (std::fabs(w - static_cast<float>(level)) < std::fabs(w - static_cast<float>(nearest))) {
            nearest = level;
        }
    }
    return nearest;
}

sim::InputCmd drive(const sim::KartState& me, sim::Tick tick, const sim::HandlingDef& h, const BotSkillDef& skill,
                    const DriveTarget& t, DriveMemory& m)
{
    // Stuck time counts world ticks: the start-up's 12 plans share the tick-0 state.
    if (!m.seen || tick != m.lastTick) {
        const uint32_t elapsed = m.seen && tick > m.lastTick ? tick - m.lastTick : 0u;
        const auto add = [elapsed](uint16_t n) {
            return static_cast<uint16_t>(std::min<uint32_t>(n + elapsed, 0xFFFF));
        };
        m.seen = true;
        m.lastTick = tick;
        m.sinceRecover = add(m.sinceRecover);
        const float speed = std::sqrt(me.velocity.x * me.velocity.x + me.velocity.z * me.velocity.z);
        m.slowTicks = m.recoverTicks == 0 && speed < kStuckSpeed && m.last.throttle != 0 ? add(m.slowTicks) : 0;
    }

    const PlannedPose p = plannedPose(me);
    const float v = predictedSpeed(p.speed, m, h);
    // The pursuit point: the aim, or, once the aim is nearer than the lookahead, the point that far along the route,
    // on the leg aim -> then. Chasing a corner point itself brings the kart to it pointing the wrong way.
    Vec3 goal = t.aim;
    const float reach = lookahead(std::fabs(v), t.edgeDistance);
    const float toAim = core::length(Vec3{t.aim.x - p.position.x, 0.0f, t.aim.z - p.position.z});
    const Vec3 leg{t.then.x - t.aim.x, 0.0f, t.then.z - t.aim.z};
    const float legLength = core::length(leg);
    if (toAim < reach && legLength > 1e-3f) {
        goal = t.aim + leg * (std::min(reach - toAim, legLength) / legLength);
    }
    // The modes judge that point; the steering pursues it from no farther than the lookahead, on the clear line to it
    // (Task 6): pursued from afar, an aim off to the side asks for an arc as wide as half the distance to it.
    const Vec3 rel{goal.x - p.position.x, 0.0f, goal.z - p.position.z};
    const float d = core::length(rel);
    const float ahead = core::dot(rel, p.forward), side = core::dot(rel, p.right);
    const float cosine = d > 1e-3f ? ahead / d : 1.0f;
    const float pursuitScale = d > reach ? reach / d : 1.0f;
    // Pure pursuit: the arc through the pursuit point has curvature 2 side / d^2, and a steer s drives curvature s /
    // lockRadius. The same sign holds reversing: a positive steer then swings the tail, and the path, to the right.
    const float curvature = d > 1e-3f ? 2.0f * side * pursuitScale / (d * d * pursuitScale * pursuitScale) : 0.0f;
    const float wanted = core::clamp(curvature * lockRadius(h, std::fabs(v)), -1.0f, 1.0f);

    if (m.recoverTicks == 0 && m.slowTicks >= kStuckTicks) {
        const bool again = m.sinceRecover < kAgainWithin;
        m.recoverTicks = again ? kAgainTicks : kRecoverTicks;
        // Away from what stopped it: forward when it stuck reversing (Task 6), else backwards. Backing, the opposite
        // lock turns the nose towards the aim; going forward, the lock towards it does.
        const bool forward = m.last.throttle < 0;
        m.recoverThrottle = forward ? int8_t{127} : int8_t{-127};
        m.recoverSteer = again ? int8_t{0} : ((wanted > 0.0f) == forward ? int8_t{127} : int8_t{-127});
        m.sinceRecover = 0;
        m.slowTicks = 0;
        m.mode = DriveMode::Pursue;
    }

    const bool behind = cosine < kAimBehindCos;
    // The radius of the arc through the aim, tangent to the heading, forward or back alike: d^2 / (2 |side|). Full
    // lock drives it only up to lockSpeed, and not at all below the circle it drives at kLockFloor: the lock cap and
    // Back take the aim's arc (a far aim moves off as the kart turns, so it cannot be circled), the grip cap the
    // pursuit's own.
    const float need = std::fabs(side) > 1e-6f ? d * d / (2.0f * std::fabs(side)) : kInf;
    const float pursuitNeed = std::fabs(curvature) > 1e-6f ? 1.0f / std::fabs(curvature) : kInf;
    const float lockCap = std::max(kLockFloor, lockSpeed(h, need));
    const float tightest = lockRadius(h, kLockFloor);
    switch (m.mode) {
    case DriveMode::Pursue:
        break;
    case DriveMode::Back:
        if (t.ram || need >= kReachMargin * tightest || m.backTicks == 0) {
            m.mode = DriveMode::Pursue;
        }
        break;
    case DriveMode::Reverse:
        if (t.ram || cosine > 0.0f || d > kReverseLeave) {
            m.mode = DriveMode::Pursue;
        }
        break;
    case DriveMode::UTurn:
        // Done once the aim is ahead; and an aim that has come near (the brain's goal moved inside the circle) is the
        // near modes' (Task 6): the U-turn would circle it for ever.
        if (cosine > kUTurnDoneCos || d < kReverseRange) {
            m.mode = DriveMode::Pursue;
        }
        break;
    }
    if ((m.mode == DriveMode::Pursue || m.mode == DriveMode::Reverse) && !t.ram && need < tightest &&
        d < kReverseRange) {
        // The other way from the way it was going; the opposite lock swings the nose (backing) or the tail (going on)
        // towards the aim.
        m.backThrottle = m.mode == DriveMode::Reverse ? int8_t{127} : int8_t{-127};
        m.mode = DriveMode::Back;
        m.turnSteer = side < 0.0f ? int8_t{127} : int8_t{-127};
        m.backTicks = kBackTicks;
    } else if (m.mode == DriveMode::Pursue && behind) {
        if (d < kReverseRange && !t.ram) {
            m.mode = DriveMode::Reverse;
        } else {
            m.mode = DriveMode::UTurn;
            m.turnSteer = side < 0.0f ? int8_t{-127} : int8_t{127};
        }
    }

    const float edgeCap = t.edgeDistance < kEdgeNear ? kEdgeSpeed : kInf;
    sim::InputCmd out;
    if (m.recoverTicks > 0) {
        --m.recoverTicks;
        out.steer = m.recoverSteer;
        out.throttle = m.recoverThrottle;
    } else if (m.mode == DriveMode::Back) {
        --m.backTicks;
        const int8_t s = m.backThrottle < 0 ? int8_t{-1} : int8_t{1};
        out.steer = m.turnSteer;
        out.throttle = static_cast<int8_t>(
            s * speedThrottle(static_cast<float>(s) * v, kReverseSpeed, static_cast<int8_t>(s * m.last.throttle)));
    } else if (m.mode == DriveMode::Reverse) {
        out.steer = coarseSteer(wanted, m.last.steer);
        out.throttle = static_cast<int8_t>(
            -speedThrottle(-v, std::min(kReverseSpeed, lockCap), static_cast<int8_t>(-m.last.throttle)));
    } else {
        float cap = edgeCap;
        if (m.mode == DriveMode::UTurn) {
            out.steer = m.turnSteer;
            cap = std::min(cap, kUTurnSpeed);
        } else {
            out.steer = coarseSteer(wanted, m.last.steer);
            const float radius = std::min(pursuitNeed, cornerRadius(p.position, t.aim, t.then));
            cap = std::min(cap, std::max(kMinSpeed, std::sqrt(skill.cornerGrip * h.maxLateralAccel * radius)));
            cap = std::min(cap, lockCap); // a kart too fast for its lock circles its aim (review C1)
        }
        // A ram brakes for nothing but an edge, the U-turn's cap (review M3), and, close in, its lock: too fast for
        // that, it circles its target and never hits it.
        const float ramCap = d < kReverseRange ? std::min(edgeCap, lockCap) : edgeCap;
        out.throttle = speedThrottle(v, t.ram && m.mode != DriveMode::UTurn ? ramCap : cap, m.last.throttle);
    }

    m.throttles[m.nextSlot] = out.throttle;
    m.nextSlot = static_cast<uint8_t>((m.nextSlot + 1) % m.throttles.size());
    m.outputs = static_cast<uint8_t>(std::min<std::size_t>(m.outputs + 1u, m.throttles.size()));
    m.last = out;
    return out;
}

} // namespace kr::bots
