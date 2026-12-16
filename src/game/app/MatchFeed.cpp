// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/app/MatchFeed.hpp"

#include "core/Quat.hpp"
#include "game/app/SeatName.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/ArenaFeatures.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <utility>

namespace kr::game {

namespace {

constexpr sim::Tick kStalePlayTicks = 30;  // D16: a Play further behind the present gets no effect or sound
constexpr sim::Tick kMultiKillTicks = 240; // D20: kills within 4 s
constexpr float kLineSeconds = 5.0f, kBannerSeconds = 2.0f;
constexpr size_t kMaxLines = 5;
// An entity last seen this long ago is forgotten: its despawn's Play, if it ever comes, is stale by then.
constexpr sim::Tick kForgetEntityTicks = 2 * kStalePlayTicks;
constexpr std::string_view kDot = " \xC2\xB7 "; // " · " in UTF-8
constexpr float kSentryEyeM = 0.6f;             // a turret's rounds leave 0.6 m above it (M6 D15)
constexpr float kTeleportJumpM = 4.0f;          // more than a frame's driving, less than any teleporter's reach
constexpr float kTeleportNearExitM = 2.0f;

std::string_view causeName(uint8_t cause)
{
    switch (static_cast<sim::DamageCause>(cause)) {
    case sim::DamageCause::Stinger:
        return "STINGER";
    case sim::DamageCause::Rocket:
        return "ROCKETS";
    case sim::DamageCause::Mine:
        return "MINE";
    case sim::DamageCause::Ram:
        return "SPIKES";
    case sim::DamageCause::Void:
        return "VOID";
    case sim::DamageCause::Shell:
        return "BOOMER";
    case sim::DamageCause::Frost:
        return "FROST";
    case sim::DamageCause::Sentry:
        return "SENTRY";
    case sim::DamageCause::Shatter:
        return "SHATTER";
    }
    return "WRECK";
}

// D20's call-outs; "" for a count that has none.
std::string_view streakName(int kills)
{
    switch (kills) {
    case 3:
        return "Revving Up";
    case 5:
        return "Full Throttle";
    case 7:
        return "Road Rage";
    case 10:
        return "Kart Tyrant";
    default:
        return "";
    }
}

std::string_view multiKillName(size_t kills)
{
    if (kills >= 4) {
        return "Mega Wreck";
    }
    return kills == 3 ? "Triple Wreck" : kills == 2 ? "Double Wreck" : "";
}

bool isSeat(uint8_t seat)
{
    return seat < sim::kMaxKarts;
}

// The cue a weapon entity's spawn or end makes; none for the kinds that make none.
std::optional<CueKind> spawnCue(sim::EntityKind kind)
{
    switch (kind) {
    case sim::EntityKind::Rocket:
        return CueKind::Launch;
    case sim::EntityKind::Mine:
        return CueKind::Drop;
    case sim::EntityKind::Shell:
        return CueKind::ShellLob;
    case sim::EntityKind::FrostShot:
        return CueKind::FrostShot;
    case sim::EntityKind::Sentry:
        return CueKind::SentryDeploy;
    default:
        return std::nullopt;
    }
}

std::optional<CueKind> endCue(sim::EntityKind kind)
{
    switch (kind) {
    case sim::EntityKind::Rocket:
        return CueKind::Explosion;
    case sim::EntityKind::Mine:
        return CueKind::MineBlast;
    case sim::EntityKind::Shell:
        return CueKind::ShellBlast;
    case sim::EntityKind::FrostShot:
        return CueKind::FrostHit;
    default:
        return std::nullopt;
    }
}

float planarDistance(core::Vec3 a, core::Vec3 b)
{
    return std::hypot(a.x - b.x, a.z - b.z);
}

} // namespace

MatchFeed::MatchFeed(sim::ArenaFeatures features) : features_(std::move(features)) {}

bool MatchFeed::inLava(core::Vec3 p) const
{
    const sim::HazardBox* hazard = sim::hazardAt(features_, p);
    return hazard != nullptr && hazard->kind == sim::HazardKind::Lava;
}

void MatchFeed::update(sim::Tick present, std::span<const net::LedgerAction> actions, const sim::WorldState& predicted,
                       uint8_t ownSeat, float dtSeconds)
{
    cues_.clear();
    for (FeedLine& line : lines_) {
        line.ageSeconds += dtSeconds;
    }
    std::erase_if(lines_, [](const FeedLine& line) { return line.ageSeconds >= kLineSeconds; });
    bannerAge_ += dtSeconds;
    if (bannerAge_ >= kBannerSeconds) {
        banner_.clear();
    }

    std::vector<sim::SimEvent> wrecks; // this update's confirmed KartWrecked, applied after the loop
    for (const net::LedgerAction& a : actions) {
        switch (a.kind) {
        case net::LedgerActionKind::Play:
            if (a.event.tick + kStalePlayTicks >= present) {
                play(a.event, predicted);
            }
            break;
        case net::LedgerActionKind::Confirm:
            if (a.event.kind == sim::EventKind::KartWrecked) {
                wrecks.push_back(a.event);
            }
            break;
        case net::LedgerActionKind::Cancel:
            cues_.push_back({CueKind::Fade, {}, a.event.seatA, a.event, {}});
            break;
        }
    }
    // A trade's two halves come in one snapshot, sorted by seat: your own death goes after that tick's kills, so the
    // kill counts whatever the seats' order.
    std::stable_sort(wrecks.begin(), wrecks.end(), [ownSeat](const sim::SimEvent& a, const sim::SimEvent& b) {
        return std::pair(a.tick, a.seatA == ownSeat) < std::pair(b.tick, b.seatA == ownSeat);
    });
    for (const sim::SimEvent& e : wrecks) {
        confirm(e, ownSeat, predicted);
    }
    stateCues(present, predicted);

    // Where each entity is now, for its despawn's Play: after the actions, so a gone entity keeps its last sighting.
    for (uint32_t i = 0; i < std::min<uint32_t>(predicted.entityCount, sim::kMaxEntities); ++i) {
        const sim::EntityState& e = predicted.entities[i];
        seen_[e.id] = {e.kind, e.position, present, e.ticksLeft};
    }
    std::erase_if(seen_, [present](const auto& kv) { return kv.second.seenTick + kForgetEntityTicks < present; });

    if (!isSeat(ownSeat) || predicted.karts[ownSeat].life != sim::LifeState::Wrecked) {
        killer_.reset();
    }
    before_ = predicted.karts;
    beforeTick_ = present;
}

void MatchFeed::play(const sim::SimEvent& e, const sim::WorldState& predicted)
{
    switch (e.kind) {
    case sim::EventKind::KartWrecked:
    case sim::EventKind::LootPicked:
        if (isSeat(e.seatA)) {
            const core::Vec3 at = predicted.karts[e.seatA].position;
            const auto cause = static_cast<sim::DamageCause>(e.reserved);
            CueKind kind = e.kind == sim::EventKind::KartWrecked ? CueKind::Wreck : CueKind::Pickup;
            if (kind == CueKind::Wreck && cause == sim::DamageCause::Shatter) {
                kind = CueKind::Shatter;
            } else if (kind == CueKind::Wreck && cause == sim::DamageCause::Void && inLava(at)) {
                kind = CueKind::LavaSink;
            }
            cues_.push_back({kind, at, e.seatA, e, {}});
        }
        break;
    case sim::EventKind::EntityDespawned: {
        // A rocket's, a mine's, a shell's or a frost shot's end, where it was last seen: a blast, unless its lifetime
        // ran out (a quiet fizzle: ticksLeft 1 in the state before the despawn's tick). A hit kart's EntityHitKart
        // comes with this same despawn, so it adds no second effect.
        const auto it = seen_.find(e.entity);
        if (it == seen_.end() || e.tick + 1 >= it->second.seenTick + it->second.ticksLeft) {
            break;
        }
        if (const std::optional<CueKind> kind = endCue(it->second.kind)) {
            cues_.push_back({*kind, it->second.position, e.seatA, e, {}});
        }
        break;
    }
    case sim::EventKind::EntitySpawned:
        // A Tri-Rocket's press, a Pocket Mine's drop, a Boomer's release, a Frost Blaster's shot or a Sentry's deploy,
        // where the entity is now; none once it is gone.
        for (uint32_t i = 0; i < std::min<uint32_t>(predicted.entityCount, sim::kMaxEntities); ++i) {
            const sim::EntityState& s = predicted.entities[i];
            if (s.id == e.entity) {
                if (const std::optional<CueKind> kind = spawnCue(s.kind)) {
                    cues_.push_back({*kind, s.position, e.seatA, e, {}});
                }
                break;
            }
        }
        break;
    default:
        break;
    }
}

void MatchFeed::confirm(const sim::SimEvent& e, uint8_t ownSeat, const sim::WorldState& predicted)
{
    if (e.kind != sim::EventKind::KartWrecked) {
        return;
    }
    const bool credited = isSeat(e.seatB);
    const auto cause = static_cast<sim::DamageCause>(e.reserved);
    std::string_view name = causeName(e.reserved);
    if (cause == sim::DamageCause::Void && isSeat(e.seatA) && inLava(predicted.karts[e.seatA].position)) {
        name = "LAVA"; // a wrecked kart stays where it died until its respawn, so the Confirm still finds it there
    } else if (cause == sim::DamageCause::Ram && credited && sim::overdriveActive(predicted.karts[e.seatB])) {
        name = "OVERDRIVE"; // the sim credits an Overdrive kill as a Ram (M6 D14); Overdrive outlasts the Confirm
    }
    std::string text = credited ? seatName(e.seatB, ownSeat) + std::string(kDot) : std::string();
    text.append(name).append(kDot).append(seatName(e.seatA, ownSeat));
    lines_.push_back({std::move(text), 0.0f});
    if (lines_.size() > kMaxLines) {
        lines_.erase(lines_.begin());
    }

    if (e.seatA == ownSeat) {
        lastDeath_ = lastDeath_ ? std::max(*lastDeath_, e.tick) : e.tick;
        streak_ = 0;
        recentKills_.clear();
        const bool followKiller = credited && static_cast<sim::DamageCause>(e.reserved) != sim::DamageCause::Void;
        killer_ = followKiller ? std::optional<uint8_t>(e.seatB) : std::nullopt;
    } else if (e.seatB == ownSeat) {
        countKill(e.tick);
    }
}

void MatchFeed::countKill(sim::Tick tick)
{
    if (lastDeath_ && tick <= *lastDeath_) {
        return; // a kill from a life already over: confirmed out of order, or a trade's other half
    }
    ++streak_;
    std::erase_if(recentKills_, [tick](sim::Tick t) { return t + kMultiKillTicks < tick; });
    recentKills_.push_back(tick);
    const std::string_view multi = multiKillName(recentKills_.size());
    const std::string_view streak = streakName(streak_);
    if (!multi.empty()) {
        setBanner(multi);
    } else if (!streak.empty()) {
        setBanner(streak);
    }
}

void MatchFeed::setBanner(std::string_view text)
{
    banner_ = text;
    bannerAge_ = 0.0f;
}

void MatchFeed::stateCues(sim::Tick present, const sim::WorldState& predicted)
{
    if (!before_) {
        return;
    }
    const auto stinger = static_cast<uint8_t>(sim::WeaponKind::Stinger);
    for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        const sim::KartState& was = (*before_)[seat];
        const sim::KartState& k = predicted.karts[seat];
        if (k.active == 0 || was.active == 0) {
            continue;
        }
        if (k.health < was.health) {
            cues_.push_back({CueKind::HitSpark, k.position, seat, {}, {}});
        }
        // A respawn runs the wreck's timer out within the ticks this update covers; a correction that undoes a
        // mispredicted wreck, or a resync that moves the clock back, does not.
        if (was.life == sim::LifeState::Wrecked && k.life == sim::LifeState::Driving && present > beforeTick_ &&
            was.respawnTicks <= present - beforeTick_) {
            cues_.push_back({CueKind::Respawn, k.position, seat, {}, {}});
        }
        if (!sim::spikeActive(was) && sim::spikeActive(k)) {
            cues_.push_back({CueKind::SpikeOn, k.position, seat, {}, {}});
        }
        if (!sim::frozen(was) && sim::frozen(k)) {
            cues_.push_back({CueKind::Freeze, k.position, seat, {}, {}});
        }
        if (!sim::overdriveActive(was) && sim::overdriveActive(k)) {
            cues_.push_back({CueKind::OverdriveOn, k.position, seat, {}, {}});
        }
        if (was.life == sim::LifeState::Driving && k.life == sim::LifeState::Driving) {
            arenaCues(was, k, seat);
        }
        if (was.weapon == stinger && k.weapon == stinger && k.ammo < was.ammo) {
            // I4: the kart this shooter attacked on a tick this update covers (the latest, if several); else ahead.
            const core::Vec3 from = sim::muzzle(k);
            core::Vec3 to = from + core::rotate(k.orientation, core::Vec3{0.0f, 0.0f, 1.0f}) *
                                       sim::weaponDef(sim::WeaponKind::Stinger).range;
            std::optional<sim::Tick> latest;
            for (const sim::KartState& target : predicted.karts) {
                if (target.active != 0 && target.lastAttacker == static_cast<int8_t>(seat) &&
                    target.lastAttackTick >= beforeTick_ && target.lastAttackTick < present &&
                    (!latest || target.lastAttackTick > *latest)) {
                    latest = target.lastAttackTick;
                    to = target.position;
                }
            }
            cues_.push_back({CueKind::Tracer, from, seat, {}, to});
        }
    }
    sentryCues(present, predicted);
}

// A launch: in a pad's box before or now, the vertical speed past half the pad's launch, and below it before. A
// teleport: a jump of more than 4 m that ends within 2 m of an exit (D6 puts the kart on the exit).
void MatchFeed::arenaCues(const sim::KartState& was, const sim::KartState& k, uint8_t seat)
{
    for (const sim::JumpPad& pad : features_.pads) {
        const float half = 0.5f * pad.launch.y;
        if (half > 0.0f && k.velocity.y >= half && was.velocity.y < half &&
            (sim::inBox(pad.min, pad.max, was.position) || sim::inBox(pad.min, pad.max, k.position))) {
            cues_.push_back({CueKind::PadLaunch, k.position, seat, {}, {}});
            return;
        }
    }
    if (core::length(k.position - was.position) > kTeleportJumpM) {
        for (const sim::Teleporter& t : features_.teleporters) {
            if (planarDistance(k.position, t.exitGround) < kTeleportNearExitM) {
                cues_.push_back({CueKind::Teleport, k.position, seat, {}, {}});
                return;
            }
        }
    }
}

// D15: a turret fired on the newest tick when its aux is back at roundTicks; each tick is looked at once.
void MatchFeed::sentryCues(sim::Tick present, const sim::WorldState& predicted)
{
    if (present <= beforeTick_) {
        return;
    }
    const uint16_t round = sim::weaponDef(sim::WeaponKind::Sentry).roundTicks;
    for (uint32_t i = 0; i < std::min<uint32_t>(predicted.entityCount, sim::kMaxEntities); ++i) {
        const sim::EntityState& e = predicted.entities[i];
        if (e.kind != sim::EntityKind::Sentry || (e.flags & sim::kEntityResting) == 0 || e.aux != round ||
            !isSeat(e.ownerSeat)) {
            continue;
        }
        const core::Vec3 from = e.position + core::Vec3{0.0f, kSentryEyeM, 0.0f};
        std::optional<sim::Tick> latest;
        std::optional<core::Vec3> to;
        float nearest = 0.0f;
        for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
            const sim::KartState& target = predicted.karts[seat];
            if (target.active == 0 || seat == e.ownerSeat) {
                continue;
            }
            if (target.lastAttacker == static_cast<int8_t>(e.ownerSeat) && target.lastAttackTick >= beforeTick_ &&
                target.lastAttackTick < present && (!latest || target.lastAttackTick > *latest)) {
                latest = target.lastAttackTick;
                to = target.position;
            } else if (!latest && target.life == sim::LifeState::Driving &&
                       (!to || core::length(target.position - from) < nearest)) {
                nearest = core::length(target.position - from);
                to = target.position;
            }
        }
        if (to) {
            cues_.push_back({CueKind::SentryTracer, from, e.ownerSeat, {}, *to});
        }
    }
}

std::span<const FeedCue> MatchFeed::cues() const
{
    return cues_;
}

std::span<const FeedLine> MatchFeed::killFeed() const
{
    return lines_;
}

const std::string& MatchFeed::banner() const
{
    return banner_;
}

std::optional<uint8_t> MatchFeed::deathCameraSeat() const
{
    return killer_;
}

} // namespace kr::game
