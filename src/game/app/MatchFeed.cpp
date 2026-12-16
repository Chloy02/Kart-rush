// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/app/MatchFeed.hpp"

#include "core/Quat.hpp"
#include "game/app/SeatName.hpp"
#include "sim/match/Weapons.hpp"

#include <algorithm>
#include <cstddef>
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
    case sim::DamageCause::Shell: // M6: plain text until M6 Task 19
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

} // namespace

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
        confirm(e, ownSeat);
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
            const CueKind kind = e.kind == sim::EventKind::KartWrecked ? CueKind::Wreck : CueKind::Pickup;
            cues_.push_back({kind, predicted.karts[e.seatA].position, e.seatA, e, {}});
        }
        break;
    case sim::EventKind::EntityDespawned: {
        // A rocket's or a mine's end, where it was last seen: a blast, unless its lifetime ran out (a quiet fizzle:
        // ticksLeft 1 in the state before the despawn's tick). A hit kart's EntityHitKart comes with this same
        // despawn, so it adds no second effect.
        const auto it = seen_.find(e.entity);
        if (it == seen_.end() || e.tick + 1 >= it->second.seenTick + it->second.ticksLeft) {
            break;
        }
        if (it->second.kind == sim::EntityKind::Rocket || it->second.kind == sim::EntityKind::Mine) {
            const CueKind kind = it->second.kind == sim::EntityKind::Rocket ? CueKind::Explosion : CueKind::MineBlast;
            cues_.push_back({kind, it->second.position, e.seatA, e, {}});
        }
        break;
    }
    case sim::EventKind::EntitySpawned:
        // A Tri-Rocket's press or a Pocket Mine's drop, where the entity is now; none once it is gone.
        for (uint32_t i = 0; i < std::min<uint32_t>(predicted.entityCount, sim::kMaxEntities); ++i) {
            const sim::EntityState& s = predicted.entities[i];
            if (s.id == e.entity && (s.kind == sim::EntityKind::Rocket || s.kind == sim::EntityKind::Mine)) {
                const CueKind kind = s.kind == sim::EntityKind::Rocket ? CueKind::Launch : CueKind::Drop;
                cues_.push_back({kind, s.position, e.seatA, e, {}});
                break;
            }
        }
        break;
    default:
        break;
    }
}

void MatchFeed::confirm(const sim::SimEvent& e, uint8_t ownSeat)
{
    if (e.kind != sim::EventKind::KartWrecked) {
        return;
    }
    const bool credited = isSeat(e.seatB);
    std::string text = credited ? seatName(e.seatB, ownSeat) + std::string(kDot) : std::string();
    text.append(causeName(e.reserved)).append(kDot).append(seatName(e.seatA, ownSeat));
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
