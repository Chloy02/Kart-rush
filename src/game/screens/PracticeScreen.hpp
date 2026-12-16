// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Practice (spec §3): you and the bots (M4; or M3's scripted karts) in a local match (LocalMatch), seen from behind
// your kart. Each frame it hands the match your input, pumps it once, and then, between pumps (rule P5), reads where
// the karts are. With combat (M3, the default) it also turns the ledger into the match feed's cues (particles, sounds,
// fades), fills the match HUD, follows your killer while you are wrecked, and ends with the winner and the results
// (D13): Enter plays a new match, Q quits. It draws presented() (M5 D14): the prediction, with a kart whose wreck is
// still tentative held as it was, which is predicted() itself whenever nothing is held. M5: OnlineScreen makes one for
// each online match (an online LocalMatchConfig), in the room's seat, with no play again.
#pragma once

#include "game/app/ChaseCamera.hpp"
#include "game/app/LocalMatch.hpp"
#include "game/app/MatchFeed.hpp"
#include "game/app/Screen.hpp"
#include "game/audio/Synth.hpp"
#include "game/render/Particles.hpp"
#include "game/render/RenderList.hpp"
#include "game/ui/Hud.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/match/MatchState.hpp"
#include "sim/match/Standings.hpp"
#include "sim/world/ArenaDef.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace kr::game {

class App;

// ---- The combat match, as pure functions of what the screen reads between pumps (tested headless) ----------------

// D13: the match; then the winner banner, with the camera on the winner, for kWinnerTicks; then the results overlay.
// From the predicted tick alone. With combat off, always Playing.
enum class MatchPhase : uint8_t { Playing, Ended, Results };
inline constexpr sim::Tick kWinnerTicks = 3 * sim::kTickHz;
[[nodiscard]] MatchPhase matchPhase(const sim::WorldState& predicted, const sim::MatchRules& rules);

// What a cue shows and plays: its particle burst and its sound, either of them possibly none. A Tracer is drawn as a
// tracer, not as particles; a Fade has neither, and fades the bursts made with its event's seed.
struct CueEffect {
    std::optional<Burst> burst;
    std::optional<SfxId> sound;
};
[[nodiscard]] CueEffect cueEffect(CueKind kind);
// The seed of the burst made for an event: equal events give equal seeds, so a Cancel's Fade finds the Play's burst.
[[nodiscard]] uint32_t eventSeed(const sim::SimEvent& e);

// The seat the camera follows: yours; your confirmed killer while you are wrecked (MatchFeed::deathCameraSeat); the
// winner, the standings' first row, once the match is over (yours if there are no rows).
[[nodiscard]] uint8_t cameraSeat(MatchPhase phase, uint8_t ownSeat, std::optional<uint8_t> killer,
                                 std::span<const sim::StandingRow> standings);

// D13's play again: Enter going down (enterDown, and not enterWasDown in the previous frame) at the results, with no
// Alt held, since Alt + Enter is fullscreen. The edge is the raw key's, so letting go of Alt while Enter is still down
// is never a press (review M1).
[[nodiscard]] bool playAgainPressed(bool results, bool enterDown, bool enterWasDown, bool altDown);

// The match HUD's model (wave-A contract notes): your health, weapon and wreck from the predicted state; the standings
// from the confirmed match block (ADR-004: the score waits for the server); the kill feed, the banner and your killer
// from the feed; a tag over every other drawn kart. Once the match is over the banner is the winner's ("YOU WIN",
// "KART 3 WINS", or "DRAW" for a shared first place), and after kWinnerTicks the results overlay is on. The caller
// adds fps, pingMs, synced, paused and view.
[[nodiscard]] HudModel matchHud(const sim::WorldState& predicted, const sim::MatchState& confirmed,
                                const sim::MatchRules& rules, uint8_t ownSeat, const MatchFeed& feed,
                                std::span<const SeatPose, sim::kMaxKarts> drawn);

class PracticeScreen final : public Screen {
  public:
    PracticeScreen(App& app, LocalMatchConfig first); // first: matchConfigFrom(app.options()), or an online match
    ~PracticeScreen() override;
    PracticeScreen(const PracticeScreen&) = delete;
    PracticeScreen& operator=(const PracticeScreen&) = delete;

    [[nodiscard]] const char* name() const override { return "practice"; }
    void update(float dtSeconds) override;
    void draw() override;
    // synced, seat, tick, active, x, y, z and speed (the own kart's, as predicted), rendered (its drawn position, as
    // [x, y, z]), karts_active, corrections, resyncs and stalls; and M3's: health, weapon, ammo, life ("driving" or
    // "wrecked") and score (the confirmed block's) of your kart; entities, pickups and wrecks (confirmed
    // EntitySpawned, LootPicked and KartWrecked, every seat's); respawns (Respawn cues); the ledger's plays, confirms
    // and cancels; cancel_then_play (Plays of an event already cancelled: there should be none); match_over and
    // results; match, this match's number and seed (1, then 2, 3, ... with each play again); presented_differs, whether
    // a tentative wreck holds a kart in what is drawn (M5 D14). The counts are this match's: Enter's new match starts
    // them again.
    [[nodiscard]] std::string telemetry() const override;
    // Stops the match. client_owner_thread_violations, server_owner_thread_violations, and spawn: the own seat's spawn
    // point as [x, z, yaw], which the drive smoke measures from; and hud_status_panel: the Status panel's inside as
    // [x, y, w, h] in screen pixels (on X11 the framebuffer's), where the goldens must match exactly across render
    // scales.
    [[nodiscard]] std::string finish() override;
    [[nodiscard]] bool ready() const override;
    [[nodiscard]] const LocalMatch& match() const; // the current one: OnlineScreen counts its owner-thread checks

  private:
    struct Round; // one match, and everything that is built afresh with it (wave-A contract notes)

    void present(float dtSeconds); // between pumps: the feed, the effects, the camera, the render list and the HUD

    App& app_;
    bool online_;     // no play again
    uint8_t ownSeat_; // 0 in practice (LocalMatch); online, StartMatch's
    std::unique_ptr<Round> round_;
    std::array<sim::SpawnPoint, sim::kMaxKarts> spawns_{};
    std::vector<core::Vec3> lootPoints_; // ArenaDef::lootPoints
    ChaseCamera camera_;
    CameraView view_;
    RenderList list_;
    HudModel hud_;
    SeatPose own_; // your seat's, as drawn this frame
    bool paused_ = false;
    bool enterHeld_ = false;   // Enter in the previous frame, Alt or not: the results' play-again edge
    uint64_t matchNumber_ = 1; // the current match's number and seed (matchConfigFrom)
};

} // namespace kr::game
