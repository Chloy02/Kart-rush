// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// ADR-006's think (M4 D1, D2, D8-D12), in the plan's order: neutral when it must be; every kart's planned pose; my
// node; the sight of the enemies; the goal and the target; the route's lookahead; drive; and fire. Every pose is
// plannedPose's, 12 ticks on, because the input decided here runs at the plan tick. core::det and + - * / sqrt only
// (the maths gate covers kr_bots). Detour queries per think, at most 12 of D17's 16: my node; the node and line of the
// target, of one other kart in turn, and of a new target (6); the goal's line; 3 lookahead lines; the edge distance;
// M6 Task 14's line to an enemy turret (13); M6 FX3's line to the held aim (14).
#include "bots/BotBrain.hpp"

#include "bots/BotRandom.hpp"
#include "core/FpEnv.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchState.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/EntityState.hpp"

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
constexpr int kRouteSteps = 4;        // D8: the route's next points that the lookahead may take
constexpr float kEdgeProbe = 3.0f;    // m: edgeDistance's reach, the drive's "near an edge"
constexpr float kAimReached = 3.0f;   // m: FX3's held aim is let go this near
constexpr sim::Tick kTargetHold = 90; // FX3: a new target this soon after the last is taken only if that one is gone
constexpr float kKeepBox = 0.75f;     // FX3: another box replaces the held one at this fraction of its distance
// D11: mines held this long go to any enemy within 15 m (5 s at first; D16). M6 (Task 14): an M6 weapon held this long
// is used as soon as it can be, so that no held weapon blocks the boxes for good.
constexpr sim::Tick kMineDropTicks = 600;
constexpr sim::Tick kWanderTicks = 600; // with no box and no target, a loot point in turn, this long each
constexpr uint32_t kAimSalt = 1;        // botHash's salt for the Tri-Rocket aim draw, plus the rockets in hand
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
constexpr sim::Tick kEscapeAfter = 90; // FX3: with a ground map, where the leave starts with a straight escape
// FX6, with a ground map: a Turn whose heading has swung this far since the last progress is making headway; and a
// kart still inside the gate's 5 m disc after kBackstopTicks, whatever it is doing, escapes straight out at once.
constexpr float kTurnHeadwayCos = 0.70710678f;                 // 45 degrees
constexpr float kBackstopRadius = 5.0f;                        // m: D15's own disc
constexpr sim::Tick kBackstopTicks = 150, kBackstopAgain = 75; // the second this soon, if the first did not get out
// The same, for loitering (ruling R-M4-1's 12 m and 15 s): no way out of kLoiterRadius in kLoiterTicks. Wider than
// the gate's disc, which a kart sweeping a patch would otherwise cross without leaving the gate's.
constexpr float kLoiterRadius = 14.0f; // m
constexpr sim::Tick kLoiterTicks = 540;
constexpr sim::Tick kGroundLoiterTicks = 420; // FX6: with a ground map, where a leave takes longer to get anywhere

// M6 Task 14. A frozen target is rammed while this speed gets there before it thaws (any bump shatters it, D13). A bot
// gets clear of an enemy in Overdrive within kOverdriveClear, and of an enemy turret within its range and the margin,
// in a clear line.
constexpr float kShatterSpeed = 15.0f;   // m/s
constexpr float kOverdriveClear = 20.0f; // m
constexpr float kTurretMargin = 3.0f;    // m

constexpr float kInf = std::numeric_limits<float>::infinity();

// v1.2's lane discipline: a way more than 107 degrees off the forward (the drive's "behind") starts behind the kart; a
// way's direction is its portal's, or, within kPortalNear of the portal, its node's centroid's.
constexpr float kWayBehindCos = -0.3f;
constexpr float kPortalNear = 3.0f; // m
// Only for a kart driving on: one stopped, reversing or crawling (backing off a dock's tip, say) turns where it is.
constexpr float kLaneSpeed = 2.0f; // m/s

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

// Task 14: what to get clear of, from planned positions, into `at`. An enemy in Overdrive within kOverdriveClear (it is
// immune, and its touch is lethal); else the nearest enemy turret within its 25 m and kTurretMargin, in a clear line
// (one Detour query, D2's proxy for the turret's sight). Ties go to the lower seat or slot. None for a kart in
// Overdrive itself, which neither can hurt.
[[nodiscard]] bool threatened(const sim::WorldState& w, uint8_t seat, Vec3 me, NavQuery& nav, Vec3& at)
{
    if (sim::overdriveActive(w.karts[seat])) {
        return false;
    }
    bool found = false;
    float best = kOverdriveClear;
    for (std::size_t e = 0; e < w.karts.size(); ++e) {
        const sim::KartState& k = w.karts[e];
        if (e == seat || !live(k) || !sim::overdriveActive(k)) {
            continue;
        }
        const Vec3 them = plannedPose(k).position;
        const float d = planarDistance(me, them);
        if (d <= best) {
            best = d;
            at = them;
            found = true;
        }
    }
    if (found) {
        return true;
    }
    const sim::EntityState* turret = nullptr;
    best = sim::weaponDef(sim::WeaponKind::Sentry).range + kTurretMargin;
    for (std::size_t i = 0; i < w.entityCount; ++i) {
        const sim::EntityState& e = w.entities[i];
        const float d = planarDistance(me, e.position);
        if (e.kind == sim::EntityKind::Sentry && e.ownerSeat != seat && d <= best) {
            best = d;
            turret = &e;
        }
    }
    if (turret != nullptr && nav.clearLine(me, turret->position)) {
        at = turret->position;
        return true;
    }
    return false;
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
        out.charge = fire_.charge;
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

int BotBrain::awayPoint(Vec3 me, Vec3 from, float least) const
{
    const Vec3 away = flat(me - from);
    const float awayLength = core::length(away);
    int best = 0;
    float bestCos = -2.0f;
    for (std::size_t i = 0; i < loot_.size(); ++i) {
        const Vec3 to = flat(loot_[i] - me);
        const float length = core::length(to);
        const float c = awayLength > 1e-3f ? core::dot(to, away) / (length * awayLength) : 1.0f;
        if (length >= least && c > bestCos) {
            best = static_cast<int>(i);
            bestCos = c;
        }
    }
    return best;
}

int BotBrain::laneExit(const PlannedPose& me, Vec3 goal, uint16_t goalNode, bool goalClear) const
{
    const NavGraph& g = nav_.graph();
    const auto direction = [&](int hop) {
        if (hop < 0) {
            return goal;
        }
        const auto v = static_cast<uint16_t>(hop);
        const Vec3 portal = g.portal(node_, v);
        return planarDistance(me.position, portal) < kPortalNear ? g.centroid(v) : portal;
    };
    const auto cosine = [&](Vec3 to) {
        const Vec3 d = flat(to - me.position);
        const float l = core::length(d);
        return l > 1e-3f ? core::dot(d, me.forward) / l : 1.0f;
    };
    // The way's first leg: straight to the goal (in a clear line, on my node or the next), else to the first hop.
    const uint16_t first = goalClear ? kNoNode : g.nextHop(node_, goalNode);
    if (!(cosine(direction(first != kNoNode && first != goalNode ? int{first} : -1)) < kWayBehindCos)) {
        return -1;
    }
    int exit = -1;
    float best = kWayBehindCos;
    for (int i = 0; i < g.degree(node_); ++i) {
        const int v = g.neighbour(node_, i);
        const float c = cosine(direction(v));
        if (c > best && g.distance(static_cast<uint16_t>(v), goalNode) < kInf) {
            best = c;
            exit = v;
        }
    }
    return exit;
}

DriveTarget BotBrain::route(const PlannedPose& me, Vec3 goal, uint16_t goalNode, bool goalClear, bool hold)
{
    // The next route points: the portals of the next hops, then the goal once its node is reached.
    std::array<Vec3, kRouteSteps + 1> points{};
    int count = 0;
    const NavGraph& g = nav_.graph();
    uint16_t u = node_;
    // v1.2, lane discipline (with arena driving): in a lane narrower than a U-turn, for a kart driving on, a way that
    // starts behind it goes through the lane's exit ahead instead (laneExit), then on by the table's hops that do not
    // lead back through my node: the kart drives on to where it can turn round, rather than turning in the lane.
    const int exit = g.hasGround() && !room_ && drive_.recoverTicks == 0 && node_ != kNoNode && me.speed > kLaneSpeed
                         ? laneExit(me, goal, goalNode, goalClear)
                         : -1;
    const bool forced = exit >= 0 && (goalClear || exit != g.nextHop(node_, goalNode));
    if (forced) {
        points[static_cast<std::size_t>(count++)] = g.portal(u, static_cast<uint16_t>(exit));
        u = static_cast<uint16_t>(exit);
    }
    while ((!goalClear || forced) && u != kNoNode && u != goalNode && count < kRouteSteps) {
        const uint16_t v = g.nextHop(u, goalNode);
        if (v == kNoNode || (forced && v == node_)) {
            break;
        }
        points[static_cast<std::size_t>(count++)] = g.portal(u, v);
        u = v;
    }
    if (count == 0 || u == goalNode) {
        points[static_cast<std::size_t>(count++)] = goal;
    } else if (forced && count == 1) {
        points[static_cast<std::size_t>(count++)] = g.centroid(u); // into the exit's node, not back out of it
    }

    DriveTarget t;
    t.edgeDistance = nav_.edgeDistance(me.position, kEdgeProbe);
    t.ground = g.hasGround() ? &g : nullptr;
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
    // FX3: the last aim holds (a portal's midpoint flips as the kart crosses polygons: on bridges, by plateau corners
    // and round Sky Docks' hub block) unless today's route has gone past it or reaches the goal.
    int held = count;
    for (int i = 0; i < count; ++i) {
        held = points[static_cast<std::size_t>(i)] == aim_ ? i : held;
    }
    const Vec3 toAim = flat(aim_ - me.position);
    if (hold && held > chosen && points[static_cast<std::size_t>(chosen)] != goal && aim_ != goal &&
        core::length(toAim) > kAimReached &&
        (core::dot(toAim, me.forward) > 0.0f || drive_.mode == DriveMode::Turn || drive_.mode == DriveMode::UTurn) &&
        nav_.clearLine(me.position, aim_)) {
        t.aim = aim_;
        t.then = held < count ? points[static_cast<std::size_t>(std::min(held + 1, count - 1))] : then_;
        return t;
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
    // FX3 (with a ground map, where turning round is slow): a target holds for kTargetHold while it is still one.
    const bool ground = nav_.graph().hasGround();
    if (ground && previous != sim::kNoSeat && target_ != previous && w.tick - targetTick_ < kTargetHold) {
        Sight only = sight;
        only.distance.fill(kInf);
        only.distance[previous] = sight.distance[previous];
        target_ = chooseTarget(w, seat, botMask_, only, *skill_, previous) == previous ? previous : target_;
    }
    if (target_ != previous) {
        targetTick_ = w.tick;
    }
    if (target_ != sim::kNoSeat && target_ != previous && target_ != planTick % sim::kMaxKarts) {
        refresh(target_, pm.position, plannedPose(w.karts[target_]).position); // a new target's line, fresh
    }
    const bool hasTarget = target_ != sim::kNoSeat;
    const bool targetClear = hasTarget && (clear_ & bit(target_)) != 0;
    const Vec3 targetAt = hasTarget ? plannedPose(w.karts[target_]).position : pm.position;
    const auto kind = static_cast<sim::WeaponKind>(me.weapon);
    // The draw is keyed on the weapon and the shot in hand, so the aim holds still while it is lined up.
    const float draw = botUnit(botHash(matchSeed_, seat, weaponTick_, kAimSalt + me.ammo));
    // Task 14: a frozen target is rammed, armed or not, while the freeze outlasts the drive there (D13).
    const bool shatter = hasTarget && w.karts[target_].freezeTicks > kPlanAheadTicks &&
                         sight.distance[target_] <= static_cast<float>(w.karts[target_].freezeTicks - kPlanAheadTicks) *
                                                        sim::kDt * kShatterSpeed;

    const int heldBox = box_;
    box_ = -1;
    if (unarmed(me) && !shatter) {
        std::array<float, sim::kMaxLootBoxes> boxDistance{};
        boxDistance.fill(kInf);
        const std::size_t boxes = std::min(loot_.size(), boxDistance.size());
        for (std::size_t i = 0; i < boxes; ++i) {
            boxDistance[i] = nav_.graph().pathDistance(pm.position, node_, loot_[i], lootNodes_[i]);
        }
        box_ = chooseBox(w, seat, loot_, std::span<const float>(boxDistance.data(), boxes));
        // FX3 (with a ground map): the box held at the last think holds while it is ready and no other is a quarter
        // nearer: a rival nearer to it, and so the choice, flips as the karts move.
        if (ground && heldBox >= 0 && box_ != heldBox && sim::lootReady(w.match, heldBox, w.tick) &&
            boxDistance[static_cast<std::size_t>(heldBox)] < kInf &&
            (box_ < 0 || !(boxDistance[static_cast<std::size_t>(box_)] <=
                           kKeepBox * boxDistance[static_cast<std::size_t>(heldBox)]))) {
            box_ = heldBox;
        }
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
        goal_ = sim::spikeActive(me) || sim::overdriveActive(me) || shatter ? Goal::Ram : Goal::Target;
        if ((kind == sim::WeaponKind::TriRockets || kind == sim::WeaponKind::FrostBlaster) && me.ammo > 0) {
            firePoint = rocketAim(me, w.karts[target_], *skill_, draw);
            if (goal_ == Goal::Target && targetClear && planarDistance(pm.position, targetAt) <= kRocketRange) {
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
            passPoint_ = awayPoint(pm.position, targetAt, kAwayMin);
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
    // FX6: a Turn that is still swinging the nose round makes progress (cut short, its next leave needed another).
    const bool headway =
        ground && drive_.mode == DriveMode::Turn && core::dot(pm.forward, progressHeading_) < kTurnHeadwayCos;
    if (!progressSeen_ || headway || planarDistance(me.position, progressFrom_) > kProgressRadius) {
        progressFrom_ = me.position;
        progressTick_ = w.tick;
        progressHeading_ = pm.forward;
    }
    if (!progressSeen_ || planarDistance(me.position, backstopFrom_) > kBackstopRadius) {
        backstopFrom_ = me.position;
        backstopTick_ = w.tick;
    }
    if (!progressSeen_ || planarDistance(me.position, loiterFrom_) > kLoiterRadius) {
        loiterFrom_ = me.position;
        loiterTick_ = w.tick;
    }
    progressSeen_ = true;
    if (leaving_ && (w.tick - leaveTick_ >= kLeaveTicks || planarDistance(me.position, leaveFrom_) > kLeaveRadius)) {
        leaving_ = false;
    }
    // Task 14: and get clear of an enemy in Overdrive or an enemy turret the same way, away from it.
    Vec3 threatAt{};
    const bool threat = threatened(w, seat, pm.position, nav_, threatAt);
    const sim::Tick noProgress = ground ? kEscapeAfter : kProgressTicks;
    // FX6: the backstop, matched to D15's gate, interrupts anything, a leave included; and neither it nor the
    // watchdog acts on a kart frozen or stunned at the plan tick, which ignores its input (they act once it thaws).
    const bool held = ground && (me.freezeTicks > kPlanAheadTicks || me.stunTicks > kPlanAheadTicks);
    const bool backstop = ground && !threat && !held && w.tick - backstopTick_ >= kBackstopTicks;
    const bool loiter = w.tick - loiterTick_ >= (ground ? kGroundLoiterTicks : kLoiterTicks);
    const bool wasLeaving = leaving_;
    if (backstop || (!leaving_ && (threat || (!held && w.tick - progressTick_ >= noProgress) || loiter))) {
        leaving_ = true;
        leaveTick_ = progressTick_ = loiterTick_ = w.tick;
        leaveFrom_ = me.position;
        if (backstop) {
            backstopTick_ = w.tick - (kBackstopTicks - kBackstopAgain);
        }
        // FX3: with a ground map, a kart with no progress first drives straight out, on or back (FX6: the backstop,
        // the clear way, straight or on half or full lock, that ends farthest from its disc's centre). FX6: and
        // leaves for the point most nearly ahead of it, which needs no turning round (FX3's, the way it drove out,
        // often lay behind it); that point may be as near as the leave's end (on Sky Docks' bridges, the docks' were
        // too near for kAwayMin).
        if (!threat && ground) {
            (void)escape(me, nav_.graph(), handling_, drive_, backstop ? &backstopFrom_ : nullptr);
        }
        // v1.2: a backstop during a leave keeps the leave's point: picked afresh, most nearly ahead of a kart part way
        // round a turn, it often lay the other way, and the kart turned back.
        const bool ahead = ground && !threat && !loiter;
        if (!(backstop && wasLeaving)) {
            leavePoint_ = awayPoint(pm.position,
                                    threat   ? threatAt
                                    : ground ? pm.position - pm.forward
                                             : goal,
                                    ahead ? kLeaveRadius : kAwayMin);
        }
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
    // FX3: the goal is the same one while its kind is, and its kart, or else its loot point, is.
    const int which = (goal_ == Goal::Target && !passing_) || goal_ == Goal::Ram ? int{target_} : int{goalNode};
    const bool holdAim = ground && goal_ == aimGoal_ && which == aimWhich_;
    room_ = !ground || uTurnRoom(pm, nav_.graph(), handling_);
    DriveTarget t = route(pm, goal, goalNode, goalClear, holdAim);
    t.ram = goal_ == Goal::Ram;
    aim_ = t.aim;
    then_ = t.then;
    aimGoal_ = goal_;
    aimWhich_ = which;
    sim::InputCmd out = drive(me, w.tick, handling_, *skill_, t, drive_);
    if (drive_.recoverTicks > 0) {
        goal_ = Goal::Recover;
    }

    // 8. Fire (D11). The mine-drop lever: mines held this long go to any enemy near, pursuer or not; and an M6 weapon
    // held this long is used as soon as it can be (Task 14).
    const bool heldLong = w.tick - weaponTick_ >= kMineDropTicks;
    BotSkillDef rule = *skill_;
    if (kind == sim::WeaponKind::PocketMines && heldLong) {
        rule.minesNeedPursuer = false;
    }
    // Easy spares the players with its mines too, the lever's included, while a bot enemy is live (D10; M4 FX1).
    bool botEnemyLive = false;
    for (std::size_t e = 0; e < w.karts.size(); ++e) {
        botEnemyLive = botEnemyLive || (e != seat && (botMask_ & bit(e)) != 0 && live(w.karts[e]));
    }
    const auto spared = static_cast<uint8_t>(skill_->sparesHumans && botEnemyLive ? ~botMask_ : 0);
    const bool lever = heldLong && me.weapon >= static_cast<uint8_t>(sim::WeaponKind::Boomer);
    bool want = lever ? canFire(me) : wantsFire(w, seat, target_, sight, rule, firePoint, spared);
    // The Boomer: pressed only with the target in reach, and held until its shell would reach it, asked afresh each
    // plan tick (Task 14). Out of reach mid-hold, it lets go: the shell flies with the charge held so far.
    uint8_t hold = 0;
    if (kind == sim::WeaponKind::Boomer) {
        const uint8_t reach = boomerCharge(me, firePoint, *skill_, handling_, draw);
        want = want && (lever || reach > 0);
        hold = std::max(reach, uint8_t{1});
    }
    uint8_t charge = 0;
    out.buttons = fireButtons(want, *skill_, fire_, charge, hold);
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
