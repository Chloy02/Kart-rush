// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Rule P9: a run that an agent started, or any off-screen run, never makes a sound on the owner's speakers.
#include "game/app/LaunchOptions.hpp"
#include "game/app/Platform.hpp"

#include <doctest/doctest.h>
#include <string>
#include <string_view>

using kr::game::LaunchOptions;
using kr::game::platform::audioRefusal;
using kr::game::platform::WindowEnv;

namespace {

// The owner's ./run.sh on their desktop: :0 with Wayland, no agent marker.
WindowEnv ownerDesktop()
{
    WindowEnv e;
    e.display = ":0";
    e.waylandDisplay = "wayland-0";
    return e;
}

} // namespace

TEST_SUITE("game/audio-guard") {
TEST_CASE("the owner's run on :0 with no marker may make sound, with or without Wayland")
{
    WindowEnv e = ownerDesktop();
    CHECK(audioRefusal(e, LaunchOptions{}).empty());
    e.waylandDisplay.clear();
    CHECK(audioRefusal(e, LaunchOptions{}).empty());
}

TEST_CASE("--no-audio refuses, even for the owner")
{
    LaunchOptions o;
    o.noAudio = true;
    const std::string refusal = audioRefusal(ownerDesktop(), o);
    CHECK(refusal.find("--no-audio") != std::string::npos);
}

TEST_CASE("a private display (scripts/offscreen.sh's Xvfb) refuses with no agent marker: env -i drops them")
{
    for (const std::string_view display : {":99", ":100", ":120.0", ":499.1"}) {
        CAPTURE(display);
        WindowEnv e;
        e.display = std::string(display);
        CHECK(audioRefusal(e, LaunchOptions{}).find("P9") != std::string::npos);
    }
}

TEST_CASE("an agent marker refuses on the owner's display, and KR_ALLOW_WINDOW=1 does not lift it")
{
    for (const std::string_view agent : {"1", "claude-code_2-1-330_agent"}) {
        CAPTURE(agent);
        WindowEnv e = ownerDesktop();
        e.agent = std::string(agent);
        CHECK(audioRefusal(e, LaunchOptions{}).find("P9") != std::string::npos);
        e.allow = "1";
        CHECK(audioRefusal(e, LaunchOptions{}).find("P9") != std::string::npos);
    }
}
} // TEST_SUITE("game/audio-guard")
