// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Rule P8: a run that an agent started never opens a window on the owner's display.
#include "game/app/Platform.hpp"

#include <doctest/doctest.h>
#include <string>
#include <string_view>
#include <utility>

using kr::game::platform::WindowEnv;
using kr::game::platform::windowRefusal;

namespace {

WindowEnv agentOn(std::string display)
{
    WindowEnv e;
    e.agent = "1";
    e.display = std::move(display);
    return e;
}

bool says(const std::string& refusal, std::string_view what)
{
    return refusal.find(what) != std::string::npos;
}

} // namespace

TEST_SUITE("game/window-guard") {
TEST_CASE("no agent marker: allowed, even on :0 with Wayland (the owner's ./run.sh)")
{
    WindowEnv owner;
    owner.display = ":0";
    owner.waylandDisplay = "wayland-0";
    CHECK(windowRefusal(owner).empty());
    owner.waylandSocket = "3";
    CHECK(windowRefusal(owner).empty());
}

TEST_CASE("an agent on a display that is not private is refused, and told the two ways out")
{
    for (const std::string_view display :
         {":0", "", "localhost:99", ":98", ":", ":99.", ":99x", ":x99", "unix:99", " :99", ":99 "}) {
        CAPTURE(display);
        const std::string refusal = windowRefusal(agentOn(std::string(display)));
        CHECK(says(refusal, "scripts/offscreen.sh"));
        CHECK(says(refusal, "KR_ALLOW_WINDOW=1"));
    }
}

TEST_CASE("an agent on a private Xvfb display, :99 and up, with no Wayland variable is allowed")
{
    for (const std::string_view display : {":99", ":120.0", ":100", ":499.1"}) {
        CAPTURE(display);
        CHECK(windowRefusal(agentOn(std::string(display))).empty());
    }
}

TEST_CASE("an agent on :99 with a Wayland variable is refused")
{
    WindowEnv viaDisplay = agentOn(":99");
    viaDisplay.waylandDisplay = "wayland-0";
    CHECK(says(windowRefusal(viaDisplay), "scripts/offscreen.sh"));

    WindowEnv viaSocket = agentOn(":99");
    viaSocket.waylandSocket = "5";
    CHECK(says(windowRefusal(viaSocket), "scripts/offscreen.sh"));
}

TEST_CASE("the owner's override: KR_ALLOW_WINDOW=1 lets an agent open a window on :0, and no other value does")
{
    WindowEnv e = agentOn(":0");
    e.waylandDisplay = "wayland-0";
    e.allow = "1";
    CHECK(windowRefusal(e).empty());
    for (const std::string_view other : {"yes", "true", "0", "", " 1", "11"}) {
        CAPTURE(other);
        e.allow = std::string(other);
        CHECK(says(windowRefusal(e), "KR_ALLOW_WINDOW=1"));
    }
}

TEST_CASE("any agent marker counts: CLAUDECODE's 1 or AI_AGENT's name")
{
    WindowEnv e = agentOn(":0");
    e.agent = "claude-code_2-1-330_agent";
    CHECK_FALSE(windowRefusal(e).empty());
}
} // TEST_SUITE("game/window-guard")
