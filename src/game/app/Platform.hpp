// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the game asks of the operating system beyond raylib: a fatal-error message, the Windows console, rule P8's
// window guard and rule P9's silence.
#pragma once

#include "game/app/LaunchOptions.hpp"

#include <string>

namespace kr::game::platform {

// Tells the player about a fatal start-up problem: a message box on Windows, where a GUI program has no console, and
// standard error elsewhere.
void showFatalError(const char* title, const char* message);

// kartrush.exe is a GUI-subsystem program (D24), which Windows starts without standard streams. Started from a
// console, it borrows the parent's for each stream that is not redirected, so --help and --version print there; a
// redirection is never stolen. Does nothing elsewhere.
void attachParentConsole();

// Rule P8: a run that an agent started never opens a window on the owner's display. The environment it reads, as values
// so that tests can try every case.
struct WindowEnv {
    std::string agent, allow, display, waylandDisplay, waylandSocket;
};

// CLAUDECODE, else AI_AGENT; KR_ALLOW_WINDOW; DISPLAY; WAYLAND_DISPLAY; WAYLAND_SOCKET. An unset variable reads as "".
[[nodiscard]] WindowEnv currentWindowEnv();

// Why this run may not open a window, or "" if it may. A run is refused when an agent started it (`agent` is not
// empty), `allow` is not "1", and the display is not private. A private display is DISPLAY ":N" or ":N.S" with N >= 99,
// with WAYLAND_DISPLAY and WAYLAND_SOCKET both empty: what scripts/offscreen.sh's Xvfb gives. The reason names the two
// ways out: scripts/offscreen.sh, and KR_ALLOW_WINDOW=1 when the owner asked for a window on their screen.
[[nodiscard]] std::string windowRefusal(const WindowEnv& e);

// Rule P9: why this run may make no sound, or "" if it may. It is refused with --no-audio, on a private display (P8's
// definition, so every scripts/offscreen.sh run), and whenever an agent started it, KR_ALLOW_WINDOW or not.
[[nodiscard]] std::string audioRefusal(const WindowEnv& e, const LaunchOptions& o);

} // namespace kr::game::platform
