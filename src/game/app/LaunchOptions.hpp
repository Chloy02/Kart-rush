// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's command line: everything after the program name when no headless mode was asked for.
#pragma once

#include "net/lobby/Discovery.hpp"
#include "sim/tools/BotHook.hpp"
#include "sim/world/Arenas.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace kr::game {

struct LaunchOptions {
    int width = 0, height = 0; // --size WxH, windowed; 0 x 0: HillRush's 80% of the monitor at 16:9, at least 960 x 540
    bool fullscreen = false;   // --fullscreen; F11 or Alt + Enter switch at any time
    float renderScale = 1.0f;  // --render-scale S, in [0.25, 1.0] (D12)
    bool vsync = true;         // --no-vsync clears it: no vsync hint and no frame-rate target, so nothing paces a frame
    int karts = 8;             // --karts N, 1-8: you plus N - 1 opponents (D4)
    bool autodrive = false;    // --autodrive: seat 0 is driven by a scripted driver, as the other karts are
    bool fixedStep = false;    // --fixed-step: virtual time, one tick per frame, the server inline (tests and goldens)
    bool glDebug = false;      // --gl-debug: the driver's debug messages in the log (Task 6 implements)
    int maxFrames = 0;         // --frames N: quit after N frames; 0 never
    float seconds = 0.0f; // --seconds N: quit after N seconds, 0 to a day; N x 60 frames under --fixed-step; 0 never
    std::string script, telemetry, screenshotDir; // --script FILE, --telemetry FILE, --screenshot-dir DIR
    std::string frameReport;                      // --frame-report FILE: the frame statistics as JSON, at the end
    bool noAudio = false;                         // --no-audio: no audio device; the game runs silent (M3 P9)
    int matchSeconds = 180;                       // --match-seconds N, 10-600: the combat match's length (M3 D3)
    bool armedKarts = false;                      // --armed-karts: the scripted karts tap fire every 90 ticks (M3 D14)
    bool scriptedKarts = false; // --scripted-karts, or --armed-karts: M3's scripted karts instead of bots (M4 D13)
    sim::BotLevel botLevel = sim::BotLevel::Normal; // --bot-skill easy|normal|hard: the bots' level (M4 D13)

    // M5 D21: online. --host and --join open the online screens instead of practice.
    bool host = false;              // --host: host a match (not with --fixed-step or --join)
    bool join = false;              // --join [ADDRESS[:PORT]]
    std::string joinAddress;        // --join's ADDRESS without its port; empty: the LAN list
    std::string name = "PLAYER";    // --name NAME, at most net::kNameBytes; the server sanitises it (D9)
    uint16_t port = net::kGamePort; // --port N, 0-65535: the host's port (0: any free one), or --join's default
    std::string password;           // --password P, at most net::kPasswordBytes
    std::string bind = "0.0.0.0";   // --bind ADDR: the host's address (B3: tests and smokes give 127.0.0.1)

    // M6 D24 (Task 17 parses them; Tasks 18 and 19 act on them): --practice skips the title, as --host and --join do;
    // --arena NAME is practice's arena, by sim::parseArenaName's kebab name (the lobby's arena table spells the same).
    bool practice = false;             // --practice
    std::optional<sim::ArenaId> arena; // --arena proving-grounds|lava-isle|sky-docks; none: the setup's, else Lava Isle
};

enum class ParseStatus : uint8_t { Run, Help, Error };

// Every argument after the program name. A headless mode never gets here: main.cpp dispatches it first. On Error,
// `error` says what was wrong, naming the option or argument.
[[nodiscard]] ParseStatus parseLaunchOptions(std::span<const std::string_view> args, LaunchOptions& out,
                                             std::string& error);

// How many frames a run makes at most, 0 for no limit: --frames, and under --fixed-step --seconds as 60 frames to the
// second, whichever is less. In real time --seconds is wall-clock time, which App watches, so it counts for nothing
// here.
[[nodiscard]] uint64_t frameLimit(const LaunchOptions& o);

// The game options' part of --help.
[[nodiscard]] std::string_view launchOptionsHelp();

struct RenderSettings; // game/render/Renderer.hpp
// What the renderer is asked for: --render-scale, and the defaults for the rest (D12). Task 10 owns it.
[[nodiscard]] RenderSettings renderSettingsFrom(const LaunchOptions& o);

} // namespace kr::game
