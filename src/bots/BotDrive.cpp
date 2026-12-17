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

// M6 FX1, with a ground map. A checked way keeps kLethalMargin from the lethal columns' centres (or, from a kart
// already nearer, gets no nearer, and never under kLethalFloor), sampled every kWayStep. Within kLethalNear of them the
// edge cap holds.
constexpr float kLethalMargin = 1.5f, kLethalFloor = 0.8f, kWayStep = 0.5f, kLethalNear = 4.0f; // m
constexpr float kTurnSpeed = 4.0f;                                                              // m/s: Turn's legs
constexpr float kWaySlip = 1.5f; // m/s: a way's arc is full lock's at this much over its speed (the tyres slip)
// Plan ticks: a leg's longest; after kLegStall of it a kart under kStalled is blocked; Turn gives up after kTurnTicks.
constexpr uint8_t kLegTicks = 75, kLegStall = 24;
constexpr float kStalled = 1.0f; // m/s
constexpr uint16_t kTurnTicks = 360;
constexpr float kTurnRoom = 3.0f;            // m: a leg on lock this long turns the nose about 50 degrees
constexpr float kTurnOverCos = -0.70710678f; // a turn's aim on the other side, more than 45 degrees off dead behind
constexpr float kWallStep = 0.5f;            // m: a way that steps up more than this is blocked (NavGraph's own number)
constexpr float kRideHeight = 0.6f;          // m: the chassis centre over the ground (sim::rideHeight, about)
constexpr float kWallNear = 0.5f;            // m: FX3, a Turn leg's wall this near the planned pose ends it
// FX3's escape: a straight way probed this far, taken when at least kEscapeLeast of it is clear, for kEscapeTicks.
constexpr float kEscapeWay = 10.0f, kEscapeLeast = 4.0f; // m
constexpr uint16_t kEscapeTicks = 75;                    // plan ticks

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

// M6 FX1: how far the way from the planned pose runs, forward (dir 1) or back (-1) on a steady `steer` at `speed`, up
// to `length` m (or, given an aim, until the kart points within 60 degrees of it), before a sample comes nearer lethal
// ground than kLethalMargin (or, from a kart already nearer, nearer than it is, or than kLethalFloor), or, with
// `walls`, steps up more than
// kWallStep from the ground it was on (a rail, a block, a wall: the kart would stop there). A positive steer bends the
// path to the right either way (the tail swings right reversing). Every way ends with `length` when clear. FX6: the
// clear part's end into endAt.
[[nodiscard]] float wayRun(const NavGraph& g, const PlannedPose& p, float dir, int8_t steer, float speed, float length,
                           const sim::HandlingDef& h, bool walls, const Vec3* aim = nullptr, bool* lethal = nullptr,
                           float* endDistance = nullptr, Vec3* endAt = nullptr)
{
    if (endDistance != nullptr) {
        *endDistance = g.lethalDistance(p.position);
    }
    if (endAt != nullptr) {
        *endAt = p.position; // FX6: where the clear part ends
    }
    // Relative to where the kart is now, a floor that each plan tick allowed a little under would ratchet it over the
    // edge; so a kart inside the margin may only keep its distance, and never below kLethalFloor.
    const float least = std::max(kLethalFloor, std::min(kLethalMargin, g.lethalDistance(p.position)));
    const float bend = dir * static_cast<float>(steer) / 127.0f / lockRadius(h, speed + kWaySlip) * kWayStep;
    Vec3 at = p.position;
    Vec3 f = p.forward;
    float ground = p.position.y - kRideHeight;
    for (float s = kWayStep; s <= length; s += kWayStep) {
        at += f * (dir * kWayStep);
        const float top = g.groundTop(at);
        const float distance = g.lethalDistance(at);
        const bool deadly = distance < least;
        if (deadly || (walls && top > ground + kWallStep)) {
            if (lethal != nullptr) {
                *lethal = deadly;
            }
            return s - kWayStep;
        }
        if (endDistance != nullptr) {
            *endDistance = distance;
        }
        if (endAt != nullptr) {
            *endAt = at;
        }
        ground = std::max(top, ground - kWallStep); // a drop, a step at a time: a ramp's sides are not walls
        f = core::normalized(f + Vec3{f.z, 0.0f, -f.x} * bend);
        if (aim != nullptr) {
            const Vec3 to{aim->x - at.x, 0.0f, aim->z - at.z};
            if (core::dot(to, f) > kUTurnDoneCos * core::length(to)) {
                return length;
            }
        }
    }
    return length;
}

// M6 FX1: the stopping distance from |v| on the brakes at half their rate, plus a metre.
[[nodiscard]] float stoppingWay(float v, const sim::HandlingDef& h)
{
    return 1.0f + v * v / h.brakeDecel;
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

float escape(const sim::KartState& me, const NavGraph& g, const sim::HandlingDef& h, DriveMemory& m, const Vec3* from)
{
    const PlannedPose p = plannedPose(me);
    const float on = wayRun(g, p, 1.0f, 0, kUTurnSpeed, kEscapeWay, h, true);
    const float back = wayRun(g, p, -1.0f, 0, kReverseSpeed, kEscapeWay, h, true);
    if (std::max(on, back) < kEscapeLeast) {
        return 0.0f;
    }
    float dir = back > on ? -1.0f : 1.0f;
    int8_t steer = 0;
    if (from != nullptr) {
        // FX6: of the straight ways and the arcs on half and full lock, on and back, the clear one whose end lies
        // farthest from `from` (straight across a bridge, both ends lay inside the gate's disc).
        float best = -1.0f;
        for (const float d : {1.0f, -1.0f}) {
            for (const int8_t s : {int8_t{0}, int8_t{64}, int8_t{-64}, int8_t{127}, int8_t{-127}}) {
                Vec3 end{};
                const float run = wayRun(g, p, d, s, d > 0.0f ? kUTurnSpeed : kReverseSpeed, kEscapeWay, h, true,
                                         nullptr, nullptr, nullptr, &end);
                const Vec3 gone{end.x - from->x, 0.0f, end.z - from->z};
                const float score = run < kEscapeLeast ? -1.0f : core::dot(gone, gone);
                if (score > best) {
                    best = score;
                    dir = d;
                    steer = s;
                }
            }
        }
    }
    m.mode = DriveMode::Pursue;
    m.recoverTicks = kEscapeTicks;
    m.recoverThrottle = static_cast<int8_t>(dir * 127.0f);
    m.recoverSteer = steer;
    m.slowTicks = 0;
    return dir;
}

bool uTurnRoom(const PlannedPose& p, const NavGraph& g, const sim::HandlingDef& h)
{
    const float speed = std::max(std::fabs(p.speed), kUTurnSpeed);
    const float half = 3.1415927f * lockRadius(h, speed + kWaySlip);
    return wayRun(g, p, 1.0f, 127, speed, half, h, true) >= half ||
           wayRun(g, p, 1.0f, -127, speed, half, h, true) >= half;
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
        // Turn (FX1) has its own way out of a blocked leg.
        m.slowTicks = m.recoverTicks == 0 && m.mode != DriveMode::Turn && speed < kStuckSpeed && m.last.throttle != 0
                          ? add(m.slowTicks)
                          : 0;
    }

    const PlannedPose p = plannedPose(me);
    const float v = predictedSpeed(p.speed, m, h);
    const NavGraph* g = t.ground; // FX1's ground map; none on Proving Grounds
    const auto clear = [&](float dir, int8_t steer, float speed, float length, bool walls, const Vec3* aim = nullptr) {
        return wayRun(*g, p, dir, steer, speed, length, h, walls, aim) >= length;
    };
    // FX3: how far a way runs before lethal ground, all of it when a wall stops the kart first (the void lies behind a
    // railed bridge's rail).
    const auto lethalRun = [&](float dir, int8_t steer, float speed, float length) {
        bool lethal = false;
        const float run = wayRun(*g, p, dir, steer, speed, length, h, true, nullptr, &lethal);
        return lethal ? run : length;
    };
    const float nearWay = stoppingWay(kReverseSpeed, h) + 1.0f; // FX3: Back's and Reverse's way, checked
    // The pursuit point: the aim, or, once the aim is nearer than the lookahead, the point that far along the route,
    // on the leg aim -> then. Chasing a corner point itself brings the kart to it pointing the wrong way.
    Vec3 goal = t.aim;
    const float reach = lookahead(std::fabs(v), t.edgeDistance);
    const float toAim = core::length(Vec3{t.aim.x - p.position.x, 0.0f, t.aim.z - p.position.z});
    const Vec3 leg{t.then.x - t.aim.x, 0.0f, t.then.z - t.aim.z};
    const float legLength = core::length(leg);
    // M7 slide: with lethal ground about, an aim within kReverseRange is passed by at least that far along the route,
    // so a doorway's midpoint inside the turning circle never asks for a three-point turn by the void.
    const float slide = g != nullptr && toAim < kReverseRange ? std::max(reach, kReverseRange) : reach;
    if (toAim < slide && legLength > 1e-3f) {
        goal = t.aim + leg * (std::min(slide - toAim, legLength) / legLength);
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
        if (g != nullptr) { // FX1: the first of these ways that is clear, else the first
            const float dir = m.recoverThrottle < 0 ? -1.0f : 1.0f;
            const int8_t steer = m.recoverSteer, other = static_cast<int8_t>(-steer);
            const std::array<std::pair<float, int8_t>, 6> ways{
                {{dir, steer}, {dir, 0}, {dir, other}, {-dir, steer}, {-dir, 0}, {-dir, other}}};
            for (const auto& [wayDir, waySteer] : ways) {
                if (clear(wayDir, waySteer, kReverseSpeed, stoppingWay(kReverseSpeed, h) + 1.0f, true)) {
                    m.recoverThrottle = static_cast<int8_t>(wayDir * 127.0f);
                    m.recoverSteer = waySteer;
                    break;
                }
            }
        }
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
        if (t.ram || need >= kReachMargin * tightest || m.backTicks == 0 ||
            (g != nullptr &&
             lethalRun(m.backThrottle < 0 ? -1.0f : 1.0f, m.turnSteer, kReverseSpeed, nearWay) < nearWay)) {
            m.mode = DriveMode::Pursue;
        }
        break;
    case DriveMode::Reverse:
        if (t.ram || cosine > 0.0f || d > kReverseLeave ||
            (g != nullptr && lethalRun(-1.0f, m.last.steer, kReverseSpeed, nearWay) < nearWay)) {
            m.mode = DriveMode::Pursue;
        }
        break;
    case DriveMode::UTurn:
        // Done once the aim is ahead; and an aim that has come near (the brain's goal moved inside the circle) is the
        // near modes' (Task 6): the U-turn would circle it for ever. FX3: with a ground map, only an aim at the route's
        // end: a route point near is passed on as the kart turns.
        if (cosine > kUTurnDoneCos || (d < kReverseRange && (g == nullptr || t.aim == t.then))) {
            m.mode = DriveMode::Pursue;
        }
        break;
    case DriveMode::Turn: {
        // FX3: and only once the pursuit's arc to the aim is clear of lethal ground: else the pursuit, blocked, began
        // another turn at once.
        const float speed = std::max(std::fabs(v), kLockFloor), way = 1.0f + 0.5f * speed;
        const int8_t steer = coarseSteer(curvature * lockRadius(h, speed), 0);
        if ((cosine > kUTurnDoneCos && (t.ram || need >= tightest || d >= kReverseRange) &&
             (g == nullptr || lethalRun(1.0f, steer, speed, way) >= way)) ||
            m.turnTicks >= kTurnTicks) {
            m.mode = DriveMode::Pursue;
        }
        break;
    }
    }
    // FX1's way forward on the U-turn's lock, at its speed or more, until it points at the aim.
    const auto uTurnClear = [&](int8_t lock) {
        const float speed = std::max(std::fabs(v), kUTurnSpeed);
        return clear(1.0f, lock, speed, 6.3f * lockRadius(h, speed + kWaySlip), true, &goal);
    };
    // FX1's three-point turn. A leg `dir` turns the nose the `sense` way on the lock dir x sense (legStraight: on no
    // lock, to drive out of a strip too narrow to turn in). The next leg is the first of these with room to turn in
    // (kTurnRoom clear): `dir` that way round; `dir` the other way round; the other way, the other way round (the turn
    // keeps the way round it takes); else whichever of those and the two straight legs runs farthest, a leg that ends
    // at a wall before one that ends at lethal ground (legCrawl: when even the best is not clear, at a crawl). A kart
    // already inside kLethalMargin takes the leg whose clear part ends farthest from lethal ground.
    const auto legRun = [&](float dir, int8_t sense, bool straight, float length, bool* lethal = nullptr,
                            float* endDistance = nullptr) {
        const float speed = std::max(std::fabs(v), kTurnSpeed);
        const auto steer = straight ? int8_t{0} : static_cast<int8_t>(dir * sense);
        return wayRun(*g, p, dir, steer, speed, length, h, true, nullptr, lethal, endDistance);
    };
    const auto nextLeg = [&](float dir) {
        const auto sense = m.turnSteer, other = static_cast<int8_t>(-m.turnSteer);
        struct Leg {
            float dir;
            int8_t sense;
            bool straight;
        };
        const std::array<Leg, 5> legs{
            {{dir, sense, false}, {dir, other, false}, {-dir, other, false}, {dir, sense, true}, {-dir, sense, true}}};
        const Leg* chosen = &legs[0];
        float farthest = -kInf;
        const bool inside = g->lethalDistance(p.position) < kLethalMargin;
        for (const Leg& option : legs) {
            bool lethal = false;
            float end = 0.0f;
            const float run = legRun(option.dir, option.sense, option.straight, kTurnRoom, &lethal, &end);
            if (!inside && !option.straight && run >= kTurnRoom) {
                chosen = &option;
                farthest = run;
                break;
            }
            const float score = inside ? end : lethal ? run - kTurnRoom : run;
            if (score > farthest) {
                farthest = score;
                chosen = &option;
            }
        }
        m.backThrottle = static_cast<int8_t>(chosen->dir * 127.0f);
        m.turnSteer = chosen->sense;
        m.legStraight = chosen->straight;
        m.legCrawl = inside || farthest < stoppingWay(kTurnSpeed, h);
        m.legTicks = 0;
    };
    const auto beginTurn = [&](int8_t sense) {
        m.mode = DriveMode::Turn;
        m.turnSteer = sense;
        m.turnTicks = 0;
        nextLeg(v < -1.0f ? -1.0f : 1.0f); // the way it is going first
    };
    // M4's near modes: Back for an aim inside the circle, Reverse for one close behind. FX3: with a ground map they are
    // taken too for an aim at the route's end (a box or a kart, to be reached: Turn's legs orbit one inside their
    // circle) where their way keeps off lethal ground; Turn otherwise (a route point behind flips as the kart backs).
    const bool backCase =
        (m.mode == DriveMode::Pursue || m.mode == DriveMode::Reverse) && !t.ram && need < tightest && d < kReverseRange;
    const bool reverseCase = !backCase && m.mode == DriveMode::Pursue && behind && d < kReverseRange && !t.ram;
    const bool nearSafe =
        g != nullptr && t.aim == t.then &&
        (backCase ? lethalRun(m.mode == DriveMode::Reverse ? 1.0f : -1.0f, side < 0.0f ? int8_t{127} : int8_t{-127},
                              kReverseSpeed, nearWay) >= nearWay
                  : reverseCase && lethalRun(-1.0f, 0, kReverseSpeed, nearWay) >= nearWay);
    if (g != nullptr && !nearSafe) {
        // FX1: an aim behind, or close by and inside the lock's circle, is turned to: a U-turn when the aim is not near
        // and the U-turn's circle is clear of lethal ground; otherwise a three-point turn, the nose towards the aim.
        const auto sense = side < 0.0f ? int8_t{-127} : int8_t{127};
        const bool inCircle = !t.ram && need < tightest && d < kReverseRange;
        if (m.mode == DriveMode::Pursue && (behind || inCircle)) {
            if (behind && (d >= kReverseRange || t.aim != t.then) && uTurnClear(sense)) { // FX3: a route point near
                m.mode = DriveMode::UTurn;
                m.turnSteer = sense;
            } else {
                beginTurn(sense);
            }
        } else if (m.mode == DriveMode::UTurn || m.mode == DriveMode::Turn) {
            // The turn keeps its way round, unless the aim has gone over to the other side and is no longer near dead
            // behind (more than 45 degrees off it): then the other way is the shorter by more than 90 degrees.
            const bool over = (side < 0.0f) != (m.turnSteer < 0) && cosine > kTurnOverCos;
            const auto lock = static_cast<int8_t>(over ? -m.turnSteer : m.turnSteer);
            if (m.mode == DriveMode::Turn) {
                m.turnSteer = lock;
            } else if (uTurnClear(lock)) {
                m.turnSteer = lock;
            } else {
                beginTurn(lock);
            }
        }
    } else if (backCase) {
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

    const bool lethalNear = g != nullptr && g->lethalDistance(p.position) < kLethalNear;
    const float edgeCap = t.edgeDistance < kEdgeNear || lethalNear ? kEdgeSpeed : kInf;
    // FX1: a recovery whose way has run onto lethal ground ends.
    if (g != nullptr && m.recoverTicks > 0 &&
        !clear(m.recoverThrottle < 0 ? -1.0f : 1.0f, m.recoverSteer, std::fabs(v), stoppingWay(std::fabs(v), h),
               false)) {
        m.recoverTicks = 0;
    }
    sim::InputCmd out;
    if (m.recoverTicks > 0) {
        --m.recoverTicks;
        out.steer = m.recoverSteer;
        out.throttle = m.recoverThrottle;
    } else if (m.mode == DriveMode::Turn) {
        // A leg ends when its way is not clear, when it is blocked, or when it is long enough; the next goes the other
        // way on the other lock, and both turn the nose the same way.
        ++m.turnTicks;
        const float dir = m.backThrottle < 0 ? -1.0f : 1.0f;
        const bool stalled = m.legTicks >= kLegStall && std::fabs(p.speed) < kStalled;
        // A crawling leg (none was clear) goes on until it would reach lethal ground; a wall stalls it. FX3: a wall
        // ends a leg only within kWallNear of the planned pose (it stops the kart; ended a stopping way off, a leg on a
        // 6 m bridge turned the nose a few degrees).
        bool lethal = false;
        const float length = stoppingWay(std::max(std::fabs(v), kTurnSpeed), h);
        const float run = legRun(dir, m.turnSteer, m.legStraight, length, &lethal);
        const bool blocked = run < length && (lethal || (!m.legCrawl && run < kWallNear));
        // FX3: a forward leg to a far aim runs on until the nose points at it (it is outside the circle): legs cut at
        // kLegTicks backed and filled in open space, slower than turning on.
        const bool longLeg = m.legTicks >= kLegTicks && (dir < 0.0f || d < kReverseRange);
        if (longLeg || stalled || blocked) {
            nextLeg(-dir);
        }
        ++m.legTicks;
        const auto s = static_cast<int8_t>(m.backThrottle < 0 ? -1 : 1);
        out.steer = m.legStraight ? int8_t{0} : static_cast<int8_t>(s * m.turnSteer);
        out.throttle =
            static_cast<int8_t>(s * speedThrottle(static_cast<float>(s) * v, m.legCrawl ? kLockFloor : kTurnSpeed,
                                                  static_cast<int8_t>(s * m.last.throttle)));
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
        float wayCap = kInf;
        if (g != nullptr && m.mode == DriveMode::Pursue) {
            // FX1: the pursuit's arc, held for half a second, keeps clear of lethal ground; else the steer level
            // nearest the wanted one whose arc does; else (FX3) it turns to the aim with Turn, crawling this plan tick
            // on the arc that runs farthest (backing off and driving on again met the same arcs again).
            const float speed = std::fabs(v), way = 1.0f + 0.5f * speed;
            // FX3: an arc that a wall ends before lethal ground is clear (lethalRun).
            const auto arcRun = [&](int8_t level) { return lethalRun(1.0f, level, speed, way); };
            if (arcRun(out.steer) < way) {
                float best = kInf, farthest = -1.0f;
                int8_t crawl = out.steer;
                wayCap = kLockFloor;
                for (const int8_t level : kSteerLevels) {
                    const float off = std::fabs(static_cast<float>(level) - wanted * 127.0f);
                    const float run = arcRun(level);
                    if (run >= way && off < best) {
                        best = off;
                        out.steer = level;
                        wayCap = kInf;
                    }
                    if (run > farthest) {
                        farthest = run;
                        crawl = level;
                    }
                }
                if (wayCap < kInf) {
                    out.steer = crawl;
                    beginTurn(side < 0.0f ? int8_t{-127} : int8_t{127});
                }
            }
            cap = std::min(cap, wayCap);
        }
        // A ram brakes for nothing but an edge, the U-turn's cap (review M3), and, close in, its lock: too fast for
        // that, it circles its target and never hits it.
        const float ramCap = std::min(d < kReverseRange ? std::min(edgeCap, lockCap) : edgeCap, wayCap);
        out.throttle = speedThrottle(v, t.ram && m.mode != DriveMode::UTurn ? ramCap : cap, m.last.throttle);
    }

    m.throttles[m.nextSlot] = out.throttle;
    m.nextSlot = static_cast<uint8_t>((m.nextSlot + 1) % m.throttles.size());
    m.outputs = static_cast<uint8_t>(std::min<std::size_t>(m.outputs + 1u, m.throttles.size()));
    m.last = out;
    return out;
}

} // namespace kr::bots
