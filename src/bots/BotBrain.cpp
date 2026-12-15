// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// ADR-006's think (M4 D1, D2, D8-D12), in the plan's order: neutral when it must be; every kart's planned pose; my
// node; the sight of the enemies; the goal and the target; the route's lookahead; drive; and fire. Every pose is
// plannedPose's, 12 ticks on, because the input decided here runs at the plan tick. core::det and + - * / sqrt only
// (the maths gate covers kr_bots). Detour queries per think, at most 12 of D17's 16: my node; the node and line of the
// target, of one other kart in turn, and of a new target (6); the goal's line; 3 lookahead lines; the edge distance.
#include "bots/BotBrain.hpp"

#include "bots/BotRandom.hpp"
#include "core/FpEnv.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchState.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/ArenaDef.hpp"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <span>
#include <stdexcept>
#include <utility>

namespace kr::bots {

namespace {

using core::Vec3;

// Task 6's levers, with D8's and D11's numbers.
constexpr int kRouteSteps = 4;            // D8: the route's next points that the lookahead may take
constexpr float kEdgeProbe = 3.0f;        // m: edgeDistance's reach, the drive's "near an edge"
constexpr sim::Tick kMineDropTicks = 600; // D11: mines held this long go to any enemy within 15 m (5 s at first; D16)
constexpr sim::Tick kWanderTicks = 600;   // with no box and no target, a loot point in turn, this long each
constexpr uint32_t kAimSalt = 1;          // botHash's salt for the Tri-Rocket aim draw, plus the rockets in hand
// A target nearer than kStandoff and off the nose is passed: the bot drives to a point away from it until it is
// kReengage away, or for kPassTicks, then turns on it from range. Circling it would never line up a shot, and a
// circling pair never leaves D15's 5 m disc.
constexpr float kStandoff = 10.0f, kReengage = 25.0f; // m
constexpr sim::Tick kPassTicks = 150;
constexpr float kAwayMin = 25.0f; // m: the nearest a point to get clear at may be
// D15's stuck, as progress: no kProgressRadius of progress in kProgressTicks, and the bot leaves for a point away from
// its goal, until it is kLeaveRadius from where it left, or for kLeaveTicks. Below the gate's 5 m and 5 s, so that it
// acts first, whatever the cause.
constexpr float kProgressRadius = 4.0f, kLeaveRadius = 12.0f; // m
constexpr sim::Tick kProgressTicks = 120, kLeaveTicks = 240;
// The same, for loitering (ruling R-M4-1's 12 m and 15 s): no way out of kLoiterRadius in kLoiterTicks. Wider than
// the gate's disc, which a kart sweeping a patch would otherwise cross without leaving the gate's.
constexpr float kLoiterRadius = 14.0f; // m
constexpr sim::Tick kLoiterTicks = 540;

constexpr float kInf = std::numeric_limits<float>::infinity();

[[nodiscard]] bool live(const sim::KartState& k)
{
    return k.active != 0 && k.life == sim::LifeState::Driving;
}

[[nodiscard]] float planarDistance(Vec3 a, Vec3 b)
{
    return core::length(Vec3{b.x - a.x, 0.0f, b.z - a.z});
}

[[nodiscard]] uint8_t bit(std::size_t seat)
{
    return static_cast<uint8_t>(1u << seat);
}

[[nodiscard]] Vec3 flat(Vec3 v)
{
    return {v.x, 0.0f, v.z};
}

} // namespace

BotBrain::BotBrain(std::shared_ptr<const NavGraph> graph, const sim::BotRequest& request)
    : nav_(std::move(graph)), handling_(request.handling), rules_(request.rules), matchSeed_(request.matchSeed),
      botMask_(request.botMask), skill_(&botSkill(request.level))
{
    if (request.arena == nullptr) {
        throw std::invalid_argument("BotBrain: the request names no arena");
    }
    const core::ScopedSimFpState fp;
    loot_ = request.arena->lootPoints;
    for (const Vec3 p : loot_) {
        lootNodes_.push_back(nav_.nearestNode(p, kSnapRadius));
    }
    seatNodes_.fill(kNoNode);
}

sim::InputCmd BotBrain::idle()
{
    drive_ = {};
    goal_ = Goal::None;
    target_ = sim::kNoSeat;
    box_ = -1;
    passing_ = leaving_ = progressSeen_ = false;
    sim::InputCmd out{};
    if (fire_.pressed) {
        out.buttons = sim::kFireReleased;
        out.charge = 1;
    }
    fire_ = {};
    return out;
}

void BotBrain::refresh(uint8_t seat, Vec3 me, Vec3 them)
{
    const uint16_t node = nav_.nearestNode(them, kSnapRadius);
    if (node != kNoNode) {
        seatNodes_[seat] = node; // off the mesh, the last node stands
    }
    clear_ =
        nav_.clearLine(me, them) ? static_cast<uint8_t>(clear_ | bit(seat)) : static_cast<uint8_t>(clear_ & ~bit(seat));
}

Sight BotBrain::look(const sim::WorldState& w, uint8_t seat, Vec3 me, sim::Tick planTick)
{
    Sight s;
    s.distance.fill(kInf);
    const std::size_t turn = planTick % sim::kMaxKarts; // the other kart refreshed this time
    for (std::size_t e = 0; e < w.karts.size(); ++e) {
        if (e == seat || !live(w.karts[e])) {
            continue;
        }
        const Vec3 them = plannedPose(w.karts[e]).position;
        if (e == target_ || e == turn) {
            refresh(static_cast<uint8_t>(e), me, them);
        }
        const bool clear = (clear_ & bit(e)) != 0;
        s.clear = static_cast<uint8_t>(s.clear | (clear ? bit(e) : 0u));
        s.distance[e] = clear ? planarDistance(me, them) : nav_.graph().pathDistance(me, node_, them, seatNodes_[e]);
    }
    return s;
}

int BotBrain::awayPoint(Vec3 me, Vec3 from) const
{
    const Vec3 away = flat(me - from);
    const float awayLength = core::length(away);
    int best = 0;
    float bestCos = -2.0f;
    for (std::size_t i = 0; i < loot_.size(); ++i) {
        const Vec3 to = flat(loot_[i] - me);
        const float length = core::length(to);
        const float c = awayLength > 1e-3f ? core::dot(to, away) / (length * awayLength) : 1.0f;
        if (length >= kAwayMin && c > bestCos) {
            best = static_cast<int>(i);
            bestCos = c;
        }
    }
    return best;
}

DriveTarget BotBrain::route(const PlannedPose& me, Vec3 goal, uint16_t goalNode, bool goalClear)
{
    // The next route points: the portals of the next hops, then the goal once its node is reached.
    std::array<Vec3, kRouteSteps + 1> points{};
    int count = 0;
    const NavGraph& g = nav_.graph();
    uint16_t u = node_;
    while (!goalClear && u != kNoNode && u != goalNode && count < kRouteSteps) {
        const uint16_t v = g.nextHop(u, goalNode);
        if (v == kNoNode) {
            break;
        }
        points[static_cast<std::size_t>(count++)] = g.portal(u, v);
        u = v;
    }
    if (count == 0 || u == goalNode) {
        points[static_cast<std::size_t>(count++)] = goal;
    }

    DriveTarget t;
    t.edgeDistance = nav_.edgeDistance(me.position, kEdgeProbe);
    // The farthest point with a clear line, at any distance (Task 6: a portal is the midpoint of an edge up to 24 m
    // long, often well off the way, and the kart pursues its aim itself); the first point otherwise, which lies on my
    // own polygon's edge (a polygon is convex). The goal's line is already known, and blocked if we are here.
    int chosen = 0;
    for (int i = u == goalNode && count > 1 ? count - 2 : count - 1; i > 0; --i) {
        if (nav_.clearLine(me.position, points[static_cast<std::size_t>(i)])) {
            chosen = i;
            break;
        }
    }
    t.aim = points[static_cast<std::size_t>(chosen)];
    t.then = points[static_cast<std::size_t>(std::min(chosen + 1, count - 1))];
    return t;
}

sim::InputCmd BotBrain::think(const sim::WorldState& w, uint8_t seat, sim::Tick planTick)
{
    const core::ScopedSimFpState fp;
    const sim::KartState& me = w.karts.at(seat);
    if (!live(me) || (rules_.combat && planTick >= rules_.matchTicks) || loot_.empty()) {
        return idle();
    }

    // 2-3. My planned pose and my node.
    const PlannedPose pm = plannedPose(me);
    const uint16_t node = nav_.nearestNode(pm.position, kSnapRadius);
    if (node != kNoNode) {
        node_ = node;
    }
    if (me.weapon != weapon_) {
        weapon_ = me.weapon;
        weaponTick_ = w.tick;
    }

    // 4-5. Sight, the target and the goal (D10).
    const Sight sight = look(w, seat, pm.position, planTick);
    const uint8_t previous = target_;
    target_ = chooseTarget(w, seat, botMask_, sight, *skill_, target_);
    if (target_ != sim::kNoSeat && target_ != previous && target_ != planTick % sim::kMaxKarts) {
        refresh(target_, pm.position, plannedPose(w.karts[target_]).position); // a new target's line, fresh
    }
    const bool hasTarget = target_ != sim::kNoSeat;
    const bool targetClear = hasTarget && (clear_ & bit(target_)) != 0;
    const Vec3 targetAt = hasTarget ? plannedPose(w.karts[target_]).position : pm.position;
    const auto kind = static_cast<sim::WeaponKind>(me.weapon);

    box_ = -1;
    if (unarmed(me)) {
        std::array<float, sim::kMaxLootBoxes> boxDistance{};
        boxDistance.fill(kInf);
        const std::size_t boxes = std::min(loot_.size(), boxDistance.size());
        for (std::size_t i = 0; i < boxes; ++i) {
            boxDistance[i] = nav_.graph().pathDistance(pm.position, node_, loot_[i], lootNodes_[i]);
        }
        box_ = chooseBox(w, seat, loot_, std::span<const float>(boxDistance.data(), boxes));
    }
    // What the kart drives at, that point's node, and whether the line to it is known to be clear.
    Vec3 goal = targetAt;
    uint16_t goalNode = hasTarget ? seatNodes_[target_] : kNoNode;
    bool goalClear = targetClear;
    Vec3 firePoint = targetAt;
    if (box_ >= 0) {
        goal_ = Goal::Box;
        goal = loot_[static_cast<std::size_t>(box_)];
        goalNode = lootNodes_[static_cast<std::size_t>(box_)];
        goalClear = nav_.clearLine(pm.position, goal);
    } else if (hasTarget) {
        goal_ = sim::spikeActive(me) ? Goal::Ram : Goal::Target;
        if (kind == sim::WeaponKind::TriRockets && me.ammo > 0) {
            // The draw is keyed on the weapon and the rocket in hand, so the aim holds still while it is lined up.
            const float draw = botUnit(botHash(matchSeed_, seat, weaponTick_, kAimSalt + me.ammo));
            firePoint = rocketAim(me, w.karts[target_], *skill_, draw);
            if (targetClear && planarDistance(pm.position, targetAt) <= kRocketRange) {
                goal = firePoint;
            }
        }
    } else {
        goal_ = Goal::None; // nothing to fetch or fight: tour the loot points
        const std::size_t i = (seat + w.tick / kWanderTicks) % loot_.size();
        goal = loot_[i];
        goalNode = lootNodes_[i];
        goalClear = nav_.clearLine(pm.position, goal);
    }

    // Close in and off the nose, a target is passed, to be turned on from range.
    if (goal_ == Goal::Target) {
        const float range = planarDistance(pm.position, targetAt);
        const bool onNose = core::dot(pm.forward, flat(targetAt - pm.position)) >= kAheadCos * range;
        if (passing_ && (target_ != passTarget_ || range > kReengage || w.tick - passTick_ >= kPassTicks)) {
            passing_ = false;
        }
        if (!passing_ && range < kStandoff && !onNose) {
            passing_ = true;
            passTarget_ = target_;
            passTick_ = w.tick;
            passPoint_ = awayPoint(pm.position, targetAt);
        }
    } else {
        passing_ = false;
    }
    bool lineKnown = !passing_;
    if (passing_) {
        goal = loot_[static_cast<std::size_t>(passPoint_)];
        goalNode = lootNodes_[static_cast<std::size_t>(passPoint_)];
    }

    // D15's stuck, as progress, and its loiter: with no progress for too long, whatever the cause, leave for a point
    // away from the goal.
    if (!progressSeen_ || planarDistance(me.position, progressFrom_) > kProgressRadius) {
        progressFrom_ = me.position;
        progressTick_ = w.tick;
    }
    if (!progressSeen_ || planarDistance(me.position, loiterFrom_) > kLoiterRadius) {
        loiterFrom_ = me.position;
        loiterTick_ = w.tick;
    }
    progressSeen_ = true;
    if (leaving_ && (w.tick - leaveTick_ >= kLeaveTicks || planarDistance(me.position, leaveFrom_) > kLeaveRadius)) {
        leaving_ = false;
    }
    if (!leaving_ && (w.tick - progressTick_ >= kProgressTicks || w.tick - loiterTick_ >= kLoiterTicks)) {
        leaving_ = true;
        leaveTick_ = progressTick_ = loiterTick_ = w.tick;
        leaveFrom_ = me.position;
        leavePoint_ = awayPoint(pm.position, goal);
    }
    if (leaving_) {
        goal_ = Goal::Recover;
        box_ = -1;
        passing_ = false;
        goal = loot_[static_cast<std::size_t>(leavePoint_)];
        goalNode = lootNodes_[static_cast<std::size_t>(leavePoint_)];
        lineKnown = false;
    }
    if (!lineKnown) {
        goalClear = nav_.clearLine(pm.position, goal);
    }

    // 6-7. The route, its lookahead, and the drive.
    DriveTarget t = route(pm, goal, goalNode, goalClear);
    t.ram = goal_ == Goal::Ram;
    aim_ = t.aim;
    sim::InputCmd out = drive(me, w.tick, handling_, *skill_, t, drive_);
    if (drive_.recoverTicks > 0) {
        goal_ = Goal::Recover;
    }

    // 8. Fire (D11). The mine-drop lever: mines held this long go to any enemy near, pursuer or not.
    BotSkillDef rule = *skill_;
    if (kind == sim::WeaponKind::PocketMines && w.tick - weaponTick_ >= kMineDropTicks) {
        rule.minesNeedPursuer = false;
    }
    // Easy spares the players with its mines too, the lever's included, while a bot enemy is live (D10; M4 FX1).
    bool botEnemyLive = false;
    for (std::size_t e = 0; e < w.karts.size(); ++e) {
        botEnemyLive = botEnemyLive || (e != seat && (botMask_ & bit(e)) != 0 && live(w.karts[e]));
    }
    const auto spared = static_cast<uint8_t>(skill_->sparesHumans && botEnemyLive ? ~botMask_ : 0);
    const bool want = wantsFire(w, seat, target_, sight, rule, firePoint, spared);
    uint8_t charge = 0;
    out.buttons = fireButtons(want, *skill_, fire_, charge);
    out.charge = charge;
    return out;
}

BotBrain::Goal BotBrain::goal() const
{
    return goal_;
}

uint8_t BotBrain::target() const
{
    return target_;
}

int BotBrain::box() const
{
    return box_;
}

core::Vec3 BotBrain::aim() const
{
    return aim_;
}

} // namespace kr::bots
