// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The heads-up display, drawn over the world from a model in plain numbers (rule P6): the title and the FPS and ping
// readouts and "Joining the local match..." until synced, each on an opaque panel (HudLayout.hpp). With `match` set,
// M3's full HUD (spec §3), v1.2 in the menus' look (Menu.hpp: rounded glass panels, the accent for your own and the
// main things, keycaps for keys): the standings in the title's place, HP and timer, the weapon, the kill feed and
// banner, name tags and health bars over karts, and the wrecked message. The pause menu and the results are menus
// (PracticeScreen), with the cards below beside them.
#pragma once

#include "core/Vec3.hpp"
#include "game/app/ChaseCamera.hpp"
#include "sim/match/Standings.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/Arenas.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace kr::game {

// A name tag and health bar over one kart (not your own).
struct HudTag {
    core::Vec3 position; // the kart's drawn position; the tag sits kTagLiftM above it
    uint8_t seat = 0;    // its name (seatName) and its bar's colour (Palette's kSeatColors)
    int health = 0;      // 0 to 100
};

struct HudModel {
    int fps = 0;
    int pingMs = -1;     // -1: no RTT sample yet
    bool synced = false; // false: "Joining the local match..." in the middle of the screen
    bool paused = false; // the pause menu is up (PracticeScreen draws it)
    sim::ArenaId arena = sim::ArenaId::ProvingGrounds; // the title panel's (hudTitle), while match is false

    // M3's match HUD. False draws M2's frames pixel for pixel, in raylib's font, so M2's goldens hold until M3 Task 12
    // sets it (review I5); every field below is read only when it is true.
    bool match = false;
    uint8_t ownSeat = 0;
    int health = 0;                          // yours, 0 to 100
    uint32_t ticksLeft = 0;                  // matchTicks - tick, 0 once the match is over
    std::vector<sim::StandingRow> standings; // best first (sim::standings of the confirmed match block)
    sim::WeaponKind weapon = sim::WeaponKind::None;
    int ammo = 0, weaponCooldown = 0;  // your kart's, as KartState has them
    std::optional<float> charge;       // M6: the Boomer's charge, 0 to 1, while fire is held (chargeBar)
    std::vector<std::string> killFeed; // newest last (MatchFeed::killFeed's texts)
    std::string banner;                // a streak or multi-kill call-out; "" for none
    CameraView view;                   // the frame's camera, for the name tags
    std::vector<HudTag> tags;
    bool wrecked = false;          // the middle: "WRECKED BY KART 3", "Respawning in 2"
    std::optional<uint8_t> killer; // your confirmed killer (MatchFeed::deathCameraSeat); none: "WRECKED"
    uint32_t respawnTicks = 0;     // your kart's, while wrecked
    bool results = false;          // the results are up (PracticeScreen's menu and drawResultsCard): no match HUD
    std::string fireKey;           // v1.2: the fire key's cap by the weapon ("Space", or the pad's "A"); "" for none
    bool gamepad = false;          // the pad was used last: fireKey is a face button
};

void drawHud(const HudModel& m, int screenWidth, int screenHeight); // at full window resolution

// v1.2: the Results card (HudLayout.hpp), right of the match menus' column. The standings, your row in the accent, and
// the match's XP: "+120 XP" and your level's progress bar.
void drawResultsCard(const HudModel& m, int xpGained, int level, float levelProgress, int screenWidth,
                     int screenHeight);
// One line of the pause menu's Controls page: the action, its keyboard keys and its pad buttons, drawn as keycaps.
struct ControlRow {
    std::string action;
    std::vector<std::string> keys, pad;
};
void drawControlsCard(std::span<const ControlRow> rows, int screenWidth, int screenHeight);

// The HUD's resources, around the window's life: App calls initHud once the window is open and shutdownHud before it
// closes. initHud loads the HUD font (D19) with HudLayout.hpp's inHudFont codepoints; false means it did not load and
// raylib's own font stands in. The match HUD alone uses it.
[[nodiscard]] bool initHud();
void shutdownHud();

// The HUD font's TrueType bytes (assets/fonts/LilitaOne-Regular.ttf, OFL-1.1), embedded at build time by
// cmake/EmbedFiles.cmake's hex mode.
[[nodiscard]] std::span<const unsigned char> embeddedHudFont();

} // namespace kr::game
