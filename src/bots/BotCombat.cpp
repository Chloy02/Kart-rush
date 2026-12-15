// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Combat decisions (M4 D10, D11). Every pose is plannedPose's, 12 ticks on, because the input decided here runs at the
// plan tick (D1). Angles are dot products only, and the one root is std::sqrt's, which IEEE 754 defines exactly (I7).
#include "bots/BotCombat.hpp"

#include "bots/BotPose.hpp"
#include "sim/match/Weapons.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <limits>

namespace kr::bots {

namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kKeepTarget = 0.75f;      // the current target is kept unless another is at least 25% nearer (D10)
constexpr float kMineClosingSpeed = 1.0f; // m/s: a pursuer behind "closes" faster than this (D11)

[[nodiscard]] bool live(const sim::KartState& k)
{
    return k.active != 0 && k.life == sim::LifeState::Driving;
}

// Still shielded at the plan tick, so a shot or a ram decided now would do nothing (D11).
[[nodiscard]] bool shielded(const sim::KartState& k)
{
    return k.invulnTicks > kPlanAheadTicks;
}

[[nodiscard]] core::Vec3 planar(core::Vec3 v)
{
    return {v.x, 0.0f, v.z};
}

// `point` within `range` of the pose and within the cone of cosine `coneCos` about its forward, in the plane.
[[nodiscard]] bool inCone(const PlannedPose& from, core::Vec3 point, float range, float coneCos)
{
    const core::Vec3 d = planar(point - from.position);
    const float dist = core::length(d);
    return dist <= range && core::dot(from.forward, d) >= coneCos * dist; // a NaN fails both
}

// The smallest root s >= lo of a s^2 + 2 b s + c = 0, or +inf. The stable form: with q = -(b + sign(b) sqrt(b^2 - ac)),
// the roots are q / a and c / q, so a near-zero a loses nothing.
[[nodiscard]] float earliestRoot(float a, float b, float c, float lo)
{
    const float disc = b * b - a * c;
    if (!(disc >= 0.0f)) {
        return kInf;
    }
    const float root = std::sqrt(disc);
    const float q = b >= 0.0f ? -(b + root) : root - b;
    float best = kInf;
    for (const float s : {a != 0.0f ? q / a : kInf, q != 0.0f ? c / q : kInf}) {
        if (s >= lo && s < best) {
            best = s;
        }
    }
    return best;
}

// D11's mine rule: a live, unshielded enemy within kMineRange at the plan tick, not one of the spared seats; with
// minesNeedPursuer, one more than 120 degrees off the forward and closing.
[[nodiscard]] bool minesWanted(const sim::WorldState& w, uint8_t me, const PlannedPose& pm, const BotSkillDef& skill,
                               uint8_t spared)
{
    const sim::KartState& k = w.karts[me];
    for (std::size_t e = 0; e < w.karts.size(); ++e) {
        const sim::KartState& enemy = w.karts[e];
        if (e == me || ((spared >> e) & 1u) != 0 || !live(enemy) || shielded(enemy)) {
            continue;
        }
        const core::Vec3 d = planar(plannedPose(enemy).position - pm.position);
        const float dist = core::length(d);
        if (!(dist <= kMineRange)) {
            continue;
        }
        if (!skill.minesNeedPursuer) {
            return true;
        }
        const float closing = core::dot(planar(k.velocity - enemy.velocity), d); // times dist
        if (core::dot(pm.forward, d) < kBehindCos * dist && closing > kMineClosingSpeed * dist) {
            return true;
        }
    }
    return false;
}

} // namespace

uint8_t chooseTarget(const sim::WorldState& w, uint8_t me, uint8_t botMask, const Sight& s, const BotSkillDef& skill,
                     uint8_t current)
{
    const auto isBot = [&](std::size_t t) { return ((botMask >> t) & 1u) != 0; };
    const auto candidate = [&](std::size_t t) { return t != me && live(w.karts[t]) && s.distance[t] < kInf; };
    bool botCandidate = false;
    for (std::size_t t = 0; t < w.karts.size(); ++t) {
        botCandidate = botCandidate || (candidate(t) && isBot(t));
    }
    const bool spare = skill.sparesHumans && botCandidate;
    const auto eligible = [&](std::size_t t) { return candidate(t) && (!spare || isBot(t)); };

    uint8_t best = sim::kNoSeat;
    for (std::size_t t = 0; t < w.karts.size(); ++t) {
        if (eligible(t) && (best == sim::kNoSeat || s.distance[t] < s.distance[best])) {
            best = static_cast<uint8_t>(t);
        }
    }
    // An eligible current target means the loop found a best (perhaps itself).
    if (current < w.karts.size() && eligible(current) && !(s.distance[best] <= kKeepTarget * s.distance[current])) {
        return current;
    }
    return best;
}

bool unarmed(const sim::KartState& k)
{
    return k.weapon == static_cast<uint8_t>(sim::WeaponKind::None) || (k.ammo == 0 && !sim::spikeActive(k));
}

int chooseBox(const sim::WorldState& w, uint8_t me, std::span<const core::Vec3> lootPoints,
              std::span<const float> boxDistance)
{
    const core::Vec3 mine = plannedPose(w.karts[me]).position;
    // The other live karts that could pick a box up, where they will be.
    std::array<core::Vec3, sim::kMaxKarts> rivals{};
    std::size_t rivalCount = 0;
    for (std::size_t t = 0; t < w.karts.size(); ++t) {
        if (t != me && live(w.karts[t]) && unarmed(w.karts[t])) {
            rivals[rivalCount++] = plannedPose(w.karts[t]).position;
        }
    }
    const std::size_t boxes =
        std::min({lootPoints.size(), boxDistance.size(), static_cast<std::size_t>(sim::kMaxLootBoxes)});
    int best = -1;
    float bestPath = kInf, bestLine = kInf; // the straight line squared: it is only compared
    for (std::size_t box = 0; box < boxes; ++box) {
        const float path = boxDistance[box];
        const float line = core::lengthSq(planar(lootPoints[box] - mine));
        if (!(path < kInf) || !sim::lootReady(w.match, static_cast<int>(box), w.tick) || path > bestPath ||
            (path == bestPath && line >= bestLine)) {
            continue;
        }
        bool blocked = false; // a rival is nearer to it
        for (std::size_t i = 0; i < rivalCount && !blocked; ++i) {
            blocked = core::lengthSq(planar(lootPoints[box] - rivals[i])) < line;
        }
        if (!blocked) {
            best = static_cast<int>(box);
            bestPath = path;
            bestLine = line;
        }
    }
    return best;
}

core::Vec3 rocketAim(const sim::KartState& me, const sim::KartState& target, const BotSkillDef& skill, float aimDraw)
{
    const PlannedPose pm = plannedPose(me), pt = plannedPose(target);
    core::Vec3 aim = pt.position;
    if (skill.leadsTarget) {
        // s seconds after the press, the rocket is (muzzle + speed (s - windup)) out along the heading from the kart,
        // which goes on at its velocity, as the target does at its own: |r + u s| = speed s - c, for s >= windup.
        const sim::WeaponDef& def = sim::weaponDef(sim::WeaponKind::TriRockets);
        const float windup = static_cast<float>(def.windupTicks) * sim::kDt;
        const float muzzleAhead = core::length(sim::muzzle(me) - me.position);
        const float c = def.speed * windup - muzzleAhead;
        const core::Vec3 r = planar(pt.position - pm.position);
        const core::Vec3 u = planar(target.velocity - me.velocity);
        const float s = earliestRoot(core::dot(u, u) - def.speed * def.speed, core::dot(r, u) + def.speed * c,
                                     core::dot(r, r) - c * c, windup);
        if (s < kInf) {
            aim = pt.position + u * s;
        }
    }
    const core::Vec3 to = planar(aim - pm.position);
    const core::Vec3 dir = core::normalized(to);
    return aim + core::Vec3{dir.z, 0.0f, -dir.x} * (aimDraw * skill.aimError * core::length(to));
}

bool wantsFire(const sim::WorldState& w, uint8_t me, uint8_t target, const Sight& s, const BotSkillDef& skill,
               core::Vec3 aimPoint, uint8_t spared)
{
    const sim::KartState& k = w.karts[me];
    if (k.ammo == 0 || k.weaponCooldown > kPlanAheadTicks) {
        return false; // an empty or spent hand, or a press the sim would ignore
    }
    const PlannedPose pm = plannedPose(k);
    const auto kind = static_cast<sim::WeaponKind>(k.weapon);
    if (kind == sim::WeaponKind::PocketMines) {
        return minesWanted(w, me, pm, skill, spared);
    }
    if (target >= w.karts.size() || target == me || !live(w.karts[target]) || shielded(w.karts[target]) ||
        ((s.clear >> target) & 1u) == 0) {
        return false;
    }
    switch (kind) {
    case sim::WeaponKind::Stinger:
        return k.ammo == sim::kStingerRounds && inCone(pm, aimPoint, skill.stingerRange, kAheadCos);
    case sim::WeaponKind::TriRockets: {
        // The sim launches along the forward at the end of the wind-up, not at the press (review M4): a kart still
        // swinging presses on the heading it will have then.
        PlannedPose launch = pm;
        launch.forward = plannedPose(k, kPlanAheadTicks + sim::weaponDef(kind).windupTicks).forward;
        return inCone(launch, aimPoint, kRocketRange, skill.fireConeCos);
    }
    case sim::WeaponKind::SpikeRing:
        return inCone(pm, aimPoint, skill.spikeRange, kAheadCos);
    default:
        return false; // None, or a value no weapon has
    }
}

uint8_t fireButtons(bool want, const BotSkillDef& skill, FireMemory& m, uint8_t& charge)
{
    charge = 0;
    const bool blind = m.blindPlans > 0;
    if (blind) {
        --m.blindPlans;
    }
    m.heldPlans = want ? static_cast<uint8_t>(std::min(m.heldPlans + 1, 255)) : uint8_t{0};
    if (m.pressed) {
        m.pressed = false;
        charge = 1;
        return sim::kFireReleased;
    }
    if (blind || m.heldPlans <= skill.reactionTicks) {
        return 0;
    }
    m.pressed = true;
    m.heldPlans = 0;
    m.blindPlans = kPlanAheadTicks;
    return sim::kFireHeld | sim::kFirePressed;
}

} // namespace kr::bots
