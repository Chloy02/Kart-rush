// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The ledger and the predicted state, turned into cues, the kill feed, banners and the death camera (M3 Task 8, D16,
// D20, D21; Review Focus 5): a mispredicted wreck never reaches the kill feed, a Cancel fades its effect, and a stale
// Play is silent. The actions come from a real EventLedger, pumped as the game pumps it.
#include "game/app/MatchFeed.hpp"

#include "core/Vec3.hpp"
#include "net/client/EventLedger.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/EntityState.hpp"
#include "support/MathTestSupport.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

using kr::core::Vec3;
using kr::game::CueKind;
using kr::game::FeedCue;
using kr::sim::DamageCause;
using kr::sim::EventKind;
using kr::sim::SimEvent;
using kr::sim::Tick;
using kr::sim::WorldState;

namespace {

constexpr uint8_t kOwn = 0;
const std::string kDot = " \xC2\xB7 "; // " · " in UTF-8

// Eight live karts at full health on a line along x, facing +Z, at the start of `tick`.
WorldState world(Tick tick)
{
    WorldState w = kr::sim::emptyWorld(1);
    w.tick = tick;
    for (size_t s = 0; s < w.karts.size(); ++s) {
        kr::sim::KartState& k = w.karts[s];
        k.position = Vec3{10.0f * static_cast<float>(s), 0.5f, 0.0f};
        k.orientation = kr::core::Quat{};
        k.health = kr::sim::kMaxHealth;
        k.lastAttacker = -1;
        k.life = kr::sim::LifeState::Driving;
        k.active = 1;
    }
    return w;
}

SimEvent wreck(Tick tick, uint8_t victim, uint8_t killer, DamageCause cause)
{
    return SimEvent{.tick = tick,
                    .kind = EventKind::KartWrecked,
                    .seatA = victim,
                    .seatB = killer,
                    .reserved = static_cast<uint8_t>(cause),
                    .entity = 0};
}

// The feed and a real ledger: each update takes the ledger's actions since the last one, as Task 12's frame does.
struct Rig {
    kr::game::MatchFeed feed;
    kr::net::EventLedger ledger;
    uint8_t own = kOwn;

    void predict(const SimEvent& e) { ledger.onPredicted(e.tick, std::span(&e, 1)); }
    void confirm(const SimEvent& e) { ledger.onConfirmed(std::span(&e, 1)); }
    void update(const WorldState& w, float dt = 1.0f / 60.0f)
    {
        feed.update(w.tick, ledger.actions(), w, own, dt);
        ledger.clearActions();
    }
    [[nodiscard]] std::vector<FeedCue> cuesOf(CueKind kind) const
    {
        std::vector<FeedCue> out;
        for (const FeedCue& c : feed.cues()) {
            if (c.kind == kind) {
                out.push_back(c);
            }
        }
        return out;
    }
};

bool closeTo(Vec3 a, Vec3 b)
{
    return kr::test::nearlyEqual(a, b, 1e-4f);
}

} // namespace

TEST_SUITE("game/match-feed") {
TEST_CASE("a predicted wreck plays a Wreck cue and no line; its Confirm gives the line")
{
    Rig r;
    WorldState w = world(100);
    w.karts[kOwn].life = kr::sim::LifeState::Wrecked;
    const SimEvent e = wreck(99, kOwn, 2, DamageCause::Rocket);
    r.predict(e);
    r.update(w);
    REQUIRE(r.feed.cues().size() == 1);
    const FeedCue& c = r.feed.cues()[0];
    CHECK(c.kind == CueKind::Wreck);
    CHECK(c.event == e);
    CHECK(c.seat == kOwn);
    CHECK(c.position == w.karts[kOwn].position);
    CHECK(r.feed.killFeed().empty());

    w.tick = 110;
    r.confirm(e);
    r.update(w);
    CHECK(r.feed.cues().empty()); // the effect played once, at the Play
    REQUIRE(r.feed.killFeed().size() == 1);
    CHECK(r.feed.killFeed()[0].text == "KART 3" + kDot + "ROCKETS" + kDot + "YOU");
}

TEST_CASE("a Cancel gives a Fade cue for that event, and never a line")
{
    Rig r;
    WorldState w = world(100);
    const SimEvent e = wreck(99, 3, 5, DamageCause::Mine);
    r.predict(e);
    r.update(w);
    REQUIRE(r.cuesOf(CueKind::Wreck).size() == 1);

    r.ledger.beginReplay(95); // a correction that no longer wrecks seat 3
    r.ledger.endReplay();
    w.tick = 101;
    r.update(w);
    REQUIRE(r.feed.cues().size() == 1);
    CHECK(r.feed.cues()[0].kind == CueKind::Fade);
    CHECK(r.feed.cues()[0].event == e);
    CHECK(r.feed.killFeed().empty());
}

TEST_CASE("a Play more than 30 ticks stale gives no cue, but its Confirm still gives the line")
{
    Rig r;
    const WorldState w = world(200);
    r.confirm(wreck(169, 4, kOwn, DamageCause::Stinger)); // never predicted: Play, then Confirm, 31 ticks behind
    r.update(w);
    CHECK(r.feed.cues().empty());
    REQUIRE(r.feed.killFeed().size() == 1);
    CHECK(r.feed.killFeed()[0].text == "YOU" + kDot + "STINGER" + kDot + "KART 5");

    const SimEvent edge = wreck(170, 5, kOwn, DamageCause::Stinger); // exactly 30 behind: still played
    r.confirm(edge);
    r.update(w);
    REQUIRE(r.feed.cues().size() == 1);
    CHECK(r.feed.cues()[0].kind == CueKind::Wreck);
    CHECK(r.feed.cues()[0].event == edge);
}

TEST_CASE("streak banners at 3, 5, 7 and 10 confirmed kills without a confirmed death; a predicted kill counts not")
{
    const std::map<int, std::string> want{
        {3, "Revving Up"}, {5, "Full Throttle"}, {7, "Road Rage"}, {10, "Kart Tyrant"}};
    Rig r;
    WorldState w = world(1000);
    for (int kill = 1; kill <= 10; ++kill) {
        CAPTURE(kill);
        w.tick += 300; // beyond the multi-kill window, and 5 s: the previous banner is over
        const SimEvent e = wreck(w.tick - 1, static_cast<uint8_t>(1 + kill % 7), kOwn, DamageCause::Rocket);
        r.predict(e);
        r.update(w, 5.0f);
        CHECK(r.feed.banner().empty()); // the Play alone is not a kill yet
        r.confirm(e);
        r.update(w, 0.1f);
        CHECK(r.feed.banner() == (want.contains(kill) ? want.at(kill) : ""));
    }

    // A confirmed death starts the count again.
    w.tick += 300;
    r.confirm(wreck(w.tick - 1, kOwn, 3, DamageCause::Ram));
    r.update(w, 5.0f);
    for (int kill = 1; kill <= 3; ++kill) {
        CAPTURE(kill);
        w.tick += 300;
        r.confirm(wreck(w.tick - 1, 4, kOwn, DamageCause::Mine));
        r.update(w, 5.0f);
        CHECK(r.feed.banner() == (kill == 3 ? "Revving Up" : ""));
    }
}

TEST_CASE("a banner lasts 2 s")
{
    Rig r;
    const WorldState w = world(1000);
    for (Tick t : {1000u, 1500u, 2000u}) {
        r.confirm(wreck(t, 2, kOwn, DamageCause::Rocket));
    }
    r.update(w, 0.0f);
    CHECK(r.feed.banner() == "Revving Up");
    r.update(w, 1.9f);
    CHECK(r.feed.banner() == "Revving Up");
    r.update(w, 0.2f);
    CHECK(r.feed.banner().empty());
}

TEST_CASE("multi-kills of 2, 3 and 4 within 240 ticks; a multi-kill's banner wins over the streak's")
{
    Rig r;
    const WorldState w = world(2000);
    const std::array<std::pair<Tick, const char*>, 4> rows{
        {{1000, ""}, {1100, "Double Wreck"}, {1200, "Triple Wreck"}, {1240, "Mega Wreck"}}};
    for (const auto& [tick, banner] : rows) {
        CAPTURE(tick);
        r.confirm(wreck(tick, 5, kOwn, DamageCause::Stinger));
        r.update(w, 0.1f);
        CHECK(r.feed.banner() == banner);
    }

    Rig apart;
    apart.confirm(wreck(100, 5, kOwn, DamageCause::Stinger));
    apart.update(w, 3.0f);
    apart.confirm(wreck(341, 6, kOwn, DamageCause::Stinger)); // 241 ticks later: not a multi-kill
    apart.update(w, 3.0f);
    CHECK(apart.feed.banner().empty());
    apart.confirm(wreck(581, 7, kOwn, DamageCause::Stinger)); // 240 later: a double, and the third kill of the streak
    apart.update(w, 3.0f);
    CHECK(apart.feed.banner() == "Double Wreck");
}

TEST_CASE("the death camera follows your confirmed killer until your kart is live again, with none for a void death")
{
    Rig r;
    WorldState w = world(500);
    w.karts[kOwn].life = kr::sim::LifeState::Wrecked;
    const SimEvent e = wreck(499, kOwn, 4, DamageCause::Mine);
    r.predict(e);
    r.update(w);
    CHECK_FALSE(r.feed.deathCameraSeat().has_value()); // it waits for the server

    w.tick = 510;
    r.confirm(e);
    r.update(w);
    CHECK(r.feed.deathCameraSeat() == std::optional<uint8_t>(4));
    w.tick = 600;
    r.confirm(wreck(599, 4, 6, DamageCause::Rocket)); // your killer's own wreck does not move the camera
    r.update(w);
    CHECK(r.feed.deathCameraSeat() == std::optional<uint8_t>(4));

    w.tick = 680;
    w.karts[kOwn].life = kr::sim::LifeState::Driving;
    r.update(w);
    CHECK_FALSE(r.feed.deathCameraSeat().has_value());

    w.tick = 800;
    w.karts[kOwn].life = kr::sim::LifeState::Wrecked;
    r.confirm(wreck(790, kOwn, 2, DamageCause::Void)); // credited, but a void death has no killer to follow
    r.update(w);
    CHECK_FALSE(r.feed.deathCameraSeat().has_value());
    r.confirm(wreck(795, kOwn, kr::sim::kNoSeat, DamageCause::Void));
    r.update(w);
    CHECK_FALSE(r.feed.deathCameraSeat().has_value());
    CHECK(r.feed.killFeed().back().text == "VOID" + kDot + "YOU");
}

TEST_CASE("HitSpark cues come from predicted health drops")
{
    Rig r;
    WorldState w = world(100);
    r.update(w);
    CHECK(r.feed.cues().empty()); // nothing to compare with yet

    w.tick = 101;
    w.karts[2].health = 55;
    r.update(w);
    REQUIRE(r.feed.cues().size() == 1);
    CHECK(r.feed.cues()[0].kind == CueKind::HitSpark);
    CHECK(r.feed.cues()[0].seat == 2);
    CHECK(r.feed.cues()[0].position == w.karts[2].position);

    w.tick = 102;
    r.update(w);
    CHECK(r.feed.cues().empty());
    w.tick = 103;
    w.karts[2].health = kr::sim::kMaxHealth; // a respawn's full health is no hit
    r.update(w);
    CHECK(r.feed.cues().empty());
}

TEST_CASE("Tracer cues on each tick a Stinger's ammo falls, the last round included, and for no other weapon")
{
    Rig r;
    WorldState w = world(100);
    w.karts[1].weapon = static_cast<uint8_t>(kr::sim::WeaponKind::Stinger);
    w.karts[1].ammo = kr::sim::kStingerRounds;
    w.karts[3].weapon = static_cast<uint8_t>(kr::sim::WeaponKind::TriRockets);
    w.karts[3].ammo = 3;
    r.update(w);

    w.tick = 101;
    w.karts[1].ammo = 119; // round 0, on the press tick
    w.karts[3].ammo = 2;   // a rocket: its effect comes from its events, not from here
    r.update(w);
    REQUIRE(r.feed.cues().size() == 1);
    CHECK(r.feed.cues()[0].kind == CueKind::Tracer);
    CHECK(r.feed.cues()[0].seat == 1);
    CHECK(closeTo(r.feed.cues()[0].position, kr::sim::muzzle(w.karts[1])));

    w.tick = 102;
    r.update(w);
    CHECK(r.feed.cues().empty());
    w.tick = 104;
    w.karts[1].ammo = 118;
    r.update(w);
    CHECK(r.cuesOf(CueKind::Tracer).size() == 1);

    w.tick = 107;
    w.karts[1].ammo = 0; // the last round (a jump, as if frames were skipped)
    r.update(w);
    CHECK(r.cuesOf(CueKind::Tracer).size() == 1);
}

TEST_CASE("a Tracer goes to the kart that the I4 rule names, and 30 m straight ahead when no kart matches")
{
    Rig r;
    WorldState w = world(100);
    w.karts[1].weapon = static_cast<uint8_t>(kr::sim::WeaponKind::Stinger);
    w.karts[1].ammo = 50;
    r.update(w);

    // The round on tick 100 locked seat 5; seat 6 was hit by the shooter long ago.
    w.tick = 101;
    w.karts[1].ammo = 49;
    w.karts[5].lastAttacker = 1;
    w.karts[5].lastAttackTick = 100;
    w.karts[6].lastAttacker = 1;
    w.karts[6].lastAttackTick = 40;
    r.update(w);
    REQUIRE(r.cuesOf(CueKind::Tracer).size() == 1);
    CHECK(closeTo(r.cuesOf(CueKind::Tracer)[0].position, kr::sim::muzzle(w.karts[1])));
    CHECK(closeTo(r.cuesOf(CueKind::Tracer)[0].to, w.karts[5].position));

    // The next round matches no kart (another seat out-damaged the shooter on seat 5): 30 m along the forward (+Z).
    w.tick = 104;
    w.karts[1].ammo = 48;
    w.karts[5].lastAttacker = 2;
    w.karts[5].lastAttackTick = 103;
    r.update(w);
    REQUIRE(r.cuesOf(CueKind::Tracer).size() == 1);
    CHECK(closeTo(r.cuesOf(CueKind::Tracer)[0].to, kr::sim::muzzle(w.karts[1]) + Vec3{0.0f, 0.0f, 30.0f}));
}

TEST_CASE("feed lines expire after 5 s, and there are at most 5, newest last")
{
    Rig r;
    WorldState w = world(100);
    for (uint8_t victim = 0; victim < 7; ++victim) {
        r.confirm(wreck(90 + victim, victim, kr::sim::kNoSeat, DamageCause::Void));
    }
    r.update(w);
    REQUIRE(r.feed.killFeed().size() == 5);
    CHECK(r.feed.killFeed().front().text == "VOID" + kDot + "KART 3");
    CHECK(r.feed.killFeed().back().text == "VOID" + kDot + "KART 7");

    r.update(w, 4.9f);
    CHECK(r.feed.killFeed().size() == 5);
    r.confirm(wreck(98, 7, 1, DamageCause::Ram));
    r.update(w, 0.2f);
    REQUIRE(r.feed.killFeed().size() == 1);
    CHECK(r.feed.killFeed()[0].text == "KART 2" + kDot + "SPIKES" + kDot + "KART 8");
    CHECK(r.feed.killFeed()[0].ageSeconds == 0.0f);
}

TEST_CASE("Plays: a pickup at the picker, a rocket's or a mine's end where it was last seen, and a fizzle is quiet")
{
    Rig r;
    WorldState w = world(500);
    const auto entity = [&](size_t i, kr::sim::EntityKind kind, uint8_t owner, Vec3 at, uint16_t ticksLeft) {
        kr::sim::EntityState& e = w.entities[i];
        e.kind = kind;
        e.ownerSeat = owner;
        e.id = kr::sim::makeEntityId(owner, 480, 0).value;
        e.position = at;
        e.ticksLeft = ticksLeft;
        return e.id;
    };
    const uint32_t rocket = entity(0, kr::sim::EntityKind::Rocket, 2, Vec3{1, 2, 3}, 100);
    const uint32_t mine = entity(1, kr::sim::EntityKind::Mine, 4, Vec3{4, 0.4f, 6}, 10);
    const uint32_t fizzle = entity(2, kr::sim::EntityKind::Rocket, 5, Vec3{7, 8, 9}, 1); // its last tick
    w.entityCount = 3;
    r.update(w);

    w.tick = 501;
    w.entityCount = 0;
    w.entities = {};
    const auto despawn = [](uint8_t owner, uint32_t id) {
        return SimEvent{.tick = 500, .kind = EventKind::EntityDespawned, .seatA = owner, .entity = id};
    };
    const std::array<SimEvent, 4> events{despawn(2, rocket), despawn(4, mine), despawn(5, fizzle),
                                         SimEvent{.tick = 500,
                                                  .kind = EventKind::LootPicked,
                                                  .seatA = 3,
                                                  .reserved = static_cast<uint8_t>(kr::sim::WeaponKind::Stinger),
                                                  .entity = 7}};
    r.ledger.onPredicted(500, events);
    r.update(w);
    CHECK(r.feed.cues().size() == 3);

    REQUIRE(r.cuesOf(CueKind::Explosion).size() == 1);
    CHECK(r.cuesOf(CueKind::Explosion)[0].position == Vec3{1, 2, 3});
    CHECK(r.cuesOf(CueKind::Explosion)[0].seat == 2);
    CHECK(r.cuesOf(CueKind::Explosion)[0].event == events[0]);
    REQUIRE(r.cuesOf(CueKind::MineBlast).size() == 1);
    CHECK(r.cuesOf(CueKind::MineBlast)[0].position == Vec3{4, 0.4f, 6});
    CHECK(r.cuesOf(CueKind::MineBlast)[0].seat == 4);
    REQUIRE(r.cuesOf(CueKind::Pickup).size() == 1);
    CHECK(r.cuesOf(CueKind::Pickup)[0].position == w.karts[3].position);
    CHECK(r.cuesOf(CueKind::Pickup)[0].seat == 3);
    CHECK(r.cuesOf(CueKind::Pickup)[0].event == events[3]);
}

TEST_CASE("Respawn and SpikeOn cues come from the predicted state")
{
    Rig r;
    WorldState w = world(100);
    w.karts[3].life = kr::sim::LifeState::Wrecked;
    w.karts[3].health = 0;
    r.update(w);

    w.tick = 101;
    w.karts[3].life = kr::sim::LifeState::Driving;
    w.karts[3].health = kr::sim::kMaxHealth;
    w.karts[4].weapon = static_cast<uint8_t>(kr::sim::WeaponKind::SpikeRing);
    w.karts[4].ammo = 0;
    w.karts[4].weaponCooldown = 359;
    r.update(w);
    REQUIRE(r.cuesOf(CueKind::Respawn).size() == 1);
    CHECK(r.cuesOf(CueKind::Respawn)[0].seat == 3);
    CHECK(r.cuesOf(CueKind::Respawn)[0].position == w.karts[3].position);
    REQUIRE(r.cuesOf(CueKind::SpikeOn).size() == 1);
    CHECK(r.cuesOf(CueKind::SpikeOn)[0].seat == 4);
    CHECK(r.feed.cues().size() == 2);

    w.tick = 102;
    w.karts[4].weaponCooldown = 358;
    r.update(w);
    CHECK(r.feed.cues().empty());
}
TEST_CASE("a mispredicted wreck that a correction undoes fades, and gives no Respawn (Review Focus 5)")
{
    Rig r;
    WorldState w = world(100);
    r.update(w);

    // Predicted: seat 3 wrecked on tick 100, its respawn delay just started.
    w.tick = 101;
    w.karts[3].life = kr::sim::LifeState::Wrecked;
    w.karts[3].health = 0;
    w.karts[3].respawnTicks = 179;
    const SimEvent e = wreck(100, 3, kOwn, DamageCause::Rocket);
    r.predict(e);
    r.update(w);
    REQUIRE(r.cuesOf(CueKind::Wreck).size() == 1);

    // The snapshot says seat 3 was never wrecked: the replay cancels the event and the kart drives on.
    r.ledger.beginReplay(95);
    r.ledger.endReplay();
    w.tick = 102;
    w.karts[3].life = kr::sim::LifeState::Driving;
    w.karts[3].health = 55;
    w.karts[3].respawnTicks = 0;
    r.update(w);
    CHECK(r.cuesOf(CueKind::Fade).size() == 1);
    CHECK(r.cuesOf(CueKind::Respawn).empty());
    CHECK(r.feed.cues().size() == 1);
}

TEST_CASE("a Respawn is the wreck's timer running out within the update; a clock gone back gives none")
{
    Rig r;
    WorldState w = world(100);
    w.karts[3].life = kr::sim::LifeState::Wrecked;
    w.karts[3].health = 0;
    w.karts[3].respawnTicks = 2; // drives again two ticks on
    r.update(w);

    w.tick = 102; // one update covering both ticks (a slow frame)
    w.karts[3].life = kr::sim::LifeState::Driving;
    w.karts[3].health = kr::sim::kMaxHealth;
    r.update(w);
    CHECK(r.cuesOf(CueKind::Respawn).size() == 1);

    // A resync that moves the clock back shows an earlier state, not a respawn.
    Rig back;
    w = world(200);
    w.karts[3].life = kr::sim::LifeState::Wrecked;
    w.karts[3].health = 0;
    w.karts[3].respawnTicks = 1;
    back.update(w);
    w.tick = 190;
    w.karts[3].life = kr::sim::LifeState::Driving;
    w.karts[3].health = kr::sim::kMaxHealth;
    back.update(w);
    CHECK(back.cuesOf(CueKind::Respawn).empty());
}

TEST_CASE("Plays: a rocket's spawn gives Launch and a mine's gives Drop, where the entity is; a Cancel fades them")
{
    Rig r;
    WorldState w = world(500);
    r.update(w);

    w.tick = 501;
    const auto entity = [&w](size_t i, kr::sim::EntityKind kind, uint8_t owner, Vec3 at) {
        kr::sim::EntityState& e = w.entities[i];
        e.kind = kind;
        e.ownerSeat = owner;
        e.id = kr::sim::makeEntityId(owner, 500, 0).value;
        e.position = at;
        e.ticksLeft = 100;
        return e.id;
    };
    const uint32_t rocket = entity(0, kr::sim::EntityKind::Rocket, 2, Vec3{1, 2, 3});
    const uint32_t mine = entity(1, kr::sim::EntityKind::Mine, 4, Vec3{4, 0.4f, 6});
    const uint32_t test = entity(2, kr::sim::EntityKind::TestRocket, 5, Vec3{7, 8, 9}); // M1's kind: no cue
    w.entityCount = 3;
    const auto spawned = [](uint8_t owner, uint32_t id) {
        return SimEvent{.tick = 500, .kind = EventKind::EntitySpawned, .seatA = owner, .entity = id};
    };
    const std::array<SimEvent, 4> events{spawned(2, rocket), spawned(4, mine), spawned(5, test),
                                         spawned(6, kr::sim::makeEntityId(6, 500, 0).value)}; // gone already: none
    r.ledger.onPredicted(500, events);
    r.update(w);
    CHECK(r.feed.cues().size() == 2);
    REQUIRE(r.cuesOf(CueKind::Launch).size() == 1);
    CHECK(r.cuesOf(CueKind::Launch)[0].position == Vec3{1, 2, 3});
    CHECK(r.cuesOf(CueKind::Launch)[0].seat == 2);
    CHECK(r.cuesOf(CueKind::Launch)[0].event == events[0]);
    REQUIRE(r.cuesOf(CueKind::Drop).size() == 1);
    CHECK(r.cuesOf(CueKind::Drop)[0].position == Vec3{4, 0.4f, 6});
    CHECK(r.cuesOf(CueKind::Drop)[0].seat == 4);
    CHECK(r.cuesOf(CueKind::Drop)[0].event == events[1]);

    // A correction in which the rocket's press never happened: its Launch fades; the other spawns happen again.
    r.ledger.beginReplay(495);
    r.ledger.onPredicted(500, std::span(events).subspan(1));
    r.ledger.endReplay();
    w.tick = 502;
    r.update(w);
    REQUIRE(r.cuesOf(CueKind::Fade).size() == 1);
    CHECK(r.cuesOf(CueKind::Fade)[0].event == events[0]);

    // A spawn's Play more than 30 ticks stale is silent, as every Play.
    Rig late;
    WorldState now = world(540);
    now.entities[0] = w.entities[0];
    now.entityCount = 1;
    late.confirm(events[0]);
    late.update(now);
    CHECK(late.feed.cues().empty());
}

TEST_CASE("a trade's kill counts whatever the seats' order: your same-tick death comes after it")
{
    // You wreck seat 3 on tick 1000, then trade with seat 5 on tick 1100: a Double Wreck, then the count restarts.
    // The snapshot sorts the trade's two events by seat, so as seat 0 your death comes first, and as seat 7 last.
    for (const uint8_t own : {uint8_t{0}, uint8_t{7}}) {
        CAPTURE(static_cast<int>(own));
        Rig r;
        r.own = own;
        const WorldState w = world(2000);
        r.confirm(wreck(1000, 3, own, DamageCause::Rocket));
        r.update(w, 3.0f);
        CHECK(r.feed.banner().empty());

        std::array<SimEvent, 2> trade{wreck(1100, 5, own, DamageCause::Rocket),
                                      wreck(1100, own, 5, DamageCause::Rocket)};
        std::sort(trade.begin(), trade.end());
        r.ledger.onConfirmed(trade);
        r.update(w, 3.0f);
        CHECK(r.feed.banner() == "Double Wreck");
        CHECK(r.feed.killFeed().size() == 3);

        // The death still ends the run: one more kill within 240 ticks is a single, not a triple.
        r.confirm(wreck(1200, 6, own, DamageCause::Rocket));
        r.update(w, 3.0f);
        CHECK(r.feed.banner().empty());
    }
}
} // TEST_SUITE("game/match-feed")
