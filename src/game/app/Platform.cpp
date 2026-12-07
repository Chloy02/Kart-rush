// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The only file with <windows.h>, which #defines DrawText and LoadImage over raylib's names.
#include "game/app/Platform.hpp"

#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace kr::game::platform {

namespace {

std::string environment(const char* name)
{
    const char* value = std::getenv(name);
    return value != nullptr ? value : "";
}

// ":N" or ":N.S" with N >= 99, and no Wayland: a display that only scripts/offscreen.sh's Xvfb sits on. A host name
// ("localhost:99") could be anywhere, so it does not count.
bool isPrivateDisplay(const WindowEnv& e)
{
    if (!e.waylandDisplay.empty() || !e.waylandSocket.empty() || !e.display.starts_with(':')) {
        return false;
    }
    const char* const end = e.display.data() + e.display.size();
    unsigned number = 0;
    const auto [stop, status] = std::from_chars(e.display.data() + 1, end, number);
    if (status != std::errc{}) {
        return false;
    }
    if (stop != end) { // then only ".S" may follow
        if (*stop != '.') {
            return false;
        }
        unsigned screen = 0;
        const auto [screenStop, screenStatus] = std::from_chars(stop + 1, end, screen);
        if (screenStatus != std::errc{} || screenStop != end) {
            return false;
        }
    }
    return number >= 99;
}

} // namespace

void showFatalError(const char* title, const char* message)
{
    std::fprintf(stderr, "%s: %s\n", title, message);
#ifdef _WIN32
    MessageBoxA(nullptr, message, title, MB_OK | MB_ICONERROR);
#endif
}

void attachParentConsole()
{
#ifdef _WIN32
    const auto redirected = [](DWORD id) {
        const HANDLE h = GetStdHandle(id);
        return h != nullptr && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN;
    };
    const bool out = redirected(STD_OUTPUT_HANDLE), err = redirected(STD_ERROR_HANDLE);
    if ((out && err) || !AttachConsole(ATTACH_PARENT_PROCESS)) {
        return; // redirected already (Wine's tests, scripts), or no console to borrow (started from Explorer)
    }
    if (!out) {
        (void)std::freopen("CONOUT$", "w", stdout);
    }
    if (!err) {
        (void)std::freopen("CONOUT$", "w", stderr);
    }
#endif
}

WindowEnv currentWindowEnv()
{
    WindowEnv e;
    e.agent = environment("CLAUDECODE");
    if (e.agent.empty()) {
        e.agent = environment("AI_AGENT");
    }
    e.allow = environment("KR_ALLOW_WINDOW");
    e.display = environment("DISPLAY");
    e.waylandDisplay = environment("WAYLAND_DISPLAY");
    e.waylandSocket = environment("WAYLAND_SOCKET");
    return e;
}

std::string windowRefusal(const WindowEnv& e)
{
    if (e.agent.empty() || e.allow == "1" || isPrivateDisplay(e)) {
        return {};
    }
    std::string where = "DISPLAY='" + e.display + "'";
    if (!e.waylandDisplay.empty() || !e.waylandSocket.empty()) {
        where += " with WAYLAND_DISPLAY or WAYLAND_SOCKET set";
    }
    return "refusing to open a window (rule P8): an agent started this run, and " + where +
           " is not a private Xvfb display (:99 or above, no Wayland). Run the game through scripts/offscreen.sh, or "
           "set KR_ALLOW_WINDOW=1 if the owner asked for a window on their screen";
}

std::string audioRefusal(const WindowEnv& e, const LaunchOptions& o)
{
    if (o.noAudio) {
        return "--no-audio was given";
    }
    if (isPrivateDisplay(e)) {
        return "rule P9: DISPLAY='" + e.display +
               "' is a private Xvfb display (scripts/offscreen.sh), which no one hears";
    }
    if (!e.agent.empty()) {
        return "rule P9: an agent started this run, and an agent never makes a sound on the owner's speakers";
    }
    return {};
}

} // namespace kr::game::platform
