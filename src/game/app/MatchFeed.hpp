// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the event ledger and the predicted state mean for the screen (M3 D16), read between pumps (rule P5). No
// raylib (rule P6): the cues are plain data that the caller turns into particles, sounds and fades.
//   - Play: an effect at once (predicted), unless the event is more than 30 ticks behind the present: a stale Play
//     is silent.
//   - Confirm: the kill feed, the streak and multi-kill banners (D20) and the death camera wait for the server. Within
//     one update, your own death is applied after the kills of its tick, so a trade's kill counts whatever the seats.
//   - Cancel: a Fade cue for the event, so the caller fades the effect it made for it.
// Stinger rounds, respawns and the Spike Ring's activation emit no event (D10): they, and the hit sparks, are read
// from the change in the predicted state between two updates. So are M6's freezes, Overdrive, Sentry rounds, jump-pad
// launches and teleports (M6 D5, D6, D13-D15), the last two against the arena's features.
#pragma once

#include "core/Vec3.hpp"
#include "net/client/EventLedger.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/EntityState.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kr::game {

enum class CueKind : uint8_t {
    Explosion,
    MineBlast,
    Wreck,
    Pickup,
    HitSpark,
    Tracer,
    Respawn,
    SpikeOn,
    Fade,
    Launch,
    Drop,
    // M6 (Task 19)
    ShellLob,     // a Shell's EntitySpawned (the Boomer's release), where the shell is
    ShellBlast,   // a Shell's EntityDespawned, not a fizzle, where it was last seen
    FrostShot,    // a FrostShot's EntitySpawned
    FrostHit,     // a FrostShot's EntityDespawned, not a fizzle
    Freeze,       // a kart's freezeTicks rising from 0, at the kart
    Shatter,      // the Play of a KartWrecked with cause Shatter, instead of its Wreck
    OverdriveOn,  // a kart's Overdrive starting, at the kart
    SentryDeploy, // a Sentry's EntitySpawned
    SentryTracer, // a resting turret's round: from 0.6 m above it to `to`, as a Tracer is drawn
    PadLaunch,    // a kart thrown up by a jump pad (its vertical speed past half the pad's launch, in its box)
    Teleport,     // a kart that jumped more than 4 m to within 2 m of a teleporter's exit, at the exit
    LavaSink      // the Play of a KartWrecked with cause Void whose victim is in a Lava hazard, instead of its Wreck
};

// One thing to show or play. seat: the kart it happens to, or the entity's owner for Explosion, MineBlast, Launch and
// Drop. event: the ledger's event for Explosion, MineBlast, Wreck, Pickup, Launch, Drop and Fade (the key a Fade
// names), otherwise all-zero. to: the Tracer's end.
// Launch and Drop come from a Rocket's or a Mine's EntitySpawned (a Tri-Rocket's press, a Pocket Mine's drop), at the
// entity's place in the predicted state; none when it is already gone.
// Explosion and MineBlast come from a Rocket's or a Mine's EntityDespawned, at its last predicted place; a despawn
// whose entity had ticksLeft 1 in the state before (a lifetime's end) is a quiet fizzle and gives none.
// The Tracer's target (review I4): it goes from muzzle(shooter) to the kart whose lastAttacker == shooter and whose
// lastAttackTick is a tick this update covers (present − 1 when it covers one), which every locked round sets, even
// at 0 damage. With no such kart (a shielded target, a lost tie, no lock), it goes to the point 30 m along the
// shooter's forward from the muzzle. A SentryTracer (M6 D15) comes from a resting turret whose aux is roundTicks (it
// fired on the update's last tick), at most once per tick; its target is found by the same rule with the turret's
// owner as the shooter, else the nearest other live kart.
struct FeedCue {
    CueKind kind;
    core::Vec3 position;
    uint8_t seat;
    sim::SimEvent event;
    core::Vec3 to;
};

// A kill-feed line, "KART 3 · ROCKETS · YOU" (killer · cause · victim), or "VOID · KART 4" with no credited seat.
// Names come from seatName (SeatName.hpp). M6: a Void wreck whose victim is in a Lava hazard says "LAVA" (D4), and a
// Ram by a killer in Overdrive says "OVERDRIVE" rather than "SPIKES" (D14).
struct FeedLine {
    std::string text;
    float ageSeconds;
};

// One MatchFeed per LocalMatch: rebuild it with each new match. It has no reset, and its ticks, deaths and entities
// are that match's.
class MatchFeed {
  public:
    MatchFeed() = default;
    explicit MatchFeed(sim::ArenaFeatures features); // the match's arena's: lava, pads and teleporters (M6)

    // present: the predicted tick (PredictedClient::predictedTick(), predicted.tick). actions: the ledger's actions
    // since the last pump, each consumed once. dtSeconds: the frame's time, which ages the lines and the banner.
    void update(sim::Tick present, std::span<const net::LedgerAction> actions, const sim::WorldState& predicted,
                uint8_t ownSeat, float dtSeconds);
    [[nodiscard]] std::span<const FeedCue> cues() const;      // this update's; cleared by the next
    [[nodiscard]] std::span<const FeedLine> killFeed() const; // at most 5, newest last, each for 5 s
    // Streak (3, 5, 7, 10 confirmed kills without a confirmed death) or multi-kill (2, 3, 4+ of your confirmed kills
    // within 240 ticks) text (D20), for 2 s; "" for none. A kill that is both shows the multi-kill.
    [[nodiscard]] const std::string& banner() const;
    [[nodiscard]] std::optional<uint8_t> deathCameraSeat() const; // your confirmed killer, while you are wrecked

  private:
    // An entity as last seen in the predicted state: its despawn event carries no kind or place.
    struct SeenEntity {
        sim::EntityKind kind;
        core::Vec3 position;
        sim::Tick seenTick;
        uint16_t ticksLeft;
    };

    void play(const sim::SimEvent& e, const sim::WorldState& predicted);
    void confirm(const sim::SimEvent& e, uint8_t ownSeat, const sim::WorldState& predicted);
    [[nodiscard]] bool inLava(core::Vec3 p) const;
    void arenaCues(const sim::KartState& was, const sim::KartState& k, uint8_t seat);
    void sentryCues(sim::Tick present, const sim::WorldState& predicted);
    void countKill(sim::Tick tick);
    void setBanner(std::string_view text);
    void stateCues(sim::Tick present, const sim::WorldState& predicted);

    sim::ArenaFeatures features_;
    std::vector<FeedCue> cues_;
    std::vector<FeedLine> lines_;
    std::string banner_;
    float bannerAge_ = 0.0f;
    std::optional<uint8_t> killer_;
    // Your confirmed record: kills since your last confirmed death, and their ticks within the multi-kill window.
    int streak_ = 0;
    std::vector<sim::Tick> recentKills_;
    std::optional<sim::Tick> lastDeath_;
    // The previous update's predicted karts and tick, for the cues read from state; nullopt before the first update.
    std::optional<std::array<sim::KartState, sim::kMaxKarts>> before_;
    sim::Tick beforeTick_ = 0;
    std::map<uint32_t, SeenEntity> seen_; // by EntityId value
};

} // namespace kr::game
