// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M6 D20 (Task 18): App's pure helpers. The settings fill what the command line left at its default, the command line
// overrides the file, and the audio settings become the mixer's buses.
#include "game/app/App.hpp"
#include "game/app/LaunchOptions.hpp"
#include "game/audio/Mixer.hpp"
#include "game/render/Renderer.hpp"
#include "game/save/Settings.hpp"

#include <doctest/doctest.h>

using kr::game::LaunchOptions;
using kr::game::MixBus;
using kr::game::Settings;

TEST_SUITE("game/app-settings") {
TEST_CASE("the defaults on both sides change nothing that the goldens see")
{
    const LaunchOptions o = kr::game::withSettings(LaunchOptions{}, Settings{});
    CHECK_FALSE(o.fullscreen);
    CHECK(o.vsync);
    CHECK(o.renderScale == 1.0f);
    CHECK(kr::game::renderSettingsFrom(o).renderScale == 1.0f);
}

TEST_CASE("the settings fill what the command line left at its default: video, and the name")
{
    Settings s;
    s.fullscreen = true;
    s.vsync = false;
    s.renderScale = 0.75f;
    s.name = "Ada";
    LaunchOptions given;
    given.karts = 3; // not a setting: passed through
    const LaunchOptions o = kr::game::withSettings(given, s);
    CHECK(o.fullscreen);
    CHECK_FALSE(o.vsync);
    CHECK(o.renderScale == 0.75f);
    CHECK(kr::game::renderSettingsFrom(o).renderScale == 0.75f);
    CHECK(o.name == "Ada");
    CHECK(o.karts == 3);
}

TEST_CASE("the command line overrides the file")
{
    LaunchOptions given;
    given.fullscreen = true;
    given.vsync = false;
    given.renderScale = 0.5f;
    given.name = "Bob";
    Settings s;
    s.renderScale = 0.9f;
    s.name = "Ada";
    const LaunchOptions o = kr::game::withSettings(given, s);
    CHECK(o.fullscreen);
    CHECK_FALSE(o.vsync);
    CHECK(o.renderScale == 0.5f);
    CHECK(o.name == "Bob");
}

TEST_CASE("the audio settings become the mixer's buses, 0 to 100 as 0 to 1, clamped")
{
    Settings s;
    s.volumeMaster = 80;
    s.volumeEffects = 100;
    s.volumeMusic = 0;
    MixBus b = kr::game::mixBusFrom(s);
    CHECK(b.master == doctest::Approx(0.8f));
    CHECK(b.effects == doctest::Approx(1.0f));
    CHECK(b.music == doctest::Approx(0.0f));
    s.volumeMaster = 150;
    s.volumeMusic = -5;
    b = kr::game::mixBusFrom(s);
    CHECK(b.master == doctest::Approx(1.0f));
    CHECK(b.music == doctest::Approx(0.0f));
}
} // TEST_SUITE("game/app-settings")
