// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/app/LaunchOptions.hpp"

#include <doctest/doctest.h>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

using kr::game::LaunchOptions;
using kr::game::ParseStatus;

namespace {

struct Parsed {
    ParseStatus status = ParseStatus::Error;
    LaunchOptions options;
    std::string error;
};

// parseLaunchOptions over `args`, into fresh options.
Parsed parse(std::initializer_list<std::string_view> args)
{
    const std::vector<std::string_view> list(args);
    Parsed p;
    p.status = kr::game::parseLaunchOptions(list, p.options, p.error);
    return p;
}

bool names(const std::string& error, std::string_view what)
{
    return error.find(what) != std::string::npos;
}

} // namespace

TEST_SUITE("game/launch-options") {
TEST_CASE("no arguments: the defaults")
{
    const Parsed p = parse({});
    REQUIRE(p.status == ParseStatus::Run);
    CHECK(p.options.width == 0);
    CHECK(p.options.height == 0);
    CHECK_FALSE(p.options.fullscreen);
    CHECK(p.options.renderScale == 1.0f);
    CHECK(p.options.karts == 8);
    CHECK_FALSE(p.options.fixedStep);
    CHECK_FALSE(p.options.glDebug);
    CHECK(p.options.maxFrames == 0);
    CHECK(p.options.script.empty());
    CHECK(p.options.telemetry.empty());
    CHECK(p.options.screenshotDir.empty());
}

TEST_CASE("--size WxH sets the window's size; a missing, zero or malformed dimension is an error")
{
    const Parsed p = parse({"--size", "1600x900"});
    REQUIRE(p.status == ParseStatus::Run);
    CHECK(p.options.width == 1600);
    CHECK(p.options.height == 900);

    for (const std::string_view bad :
         {"1600", "0x10", "x", "1600x", "x900", "-1600x900", "1600x900x2", "16OOx900", ""}) {
        CAPTURE(bad);
        const Parsed e = parse({"--size", bad});
        CHECK(e.status == ParseStatus::Error);
        CHECK(names(e.error, "--size"));
    }
}

TEST_CASE("--karts takes 1 to 8 (D4)")
{
    CHECK(parse({"--karts", "1"}).options.karts == 1);
    CHECK(parse({"--karts", "8"}).options.karts == 8);
    for (const std::string_view bad : {"0", "9", "-1", "two"}) {
        CAPTURE(bad);
        const Parsed e = parse({"--karts", bad});
        CHECK(e.status == ParseStatus::Error);
        CHECK(names(e.error, "--karts"));
    }
}

TEST_CASE("--render-scale takes 0.25 to 1.0 (D12)")
{
    CHECK(parse({"--render-scale", "0.25"}).options.renderScale == 0.25f);
    CHECK(parse({"--render-scale", "0.75"}).options.renderScale == 0.75f);
    CHECK(parse({"--render-scale", "1"}).options.renderScale == 1.0f);
    for (const std::string_view bad : {"0.2", "1.5", "nan", "abc", "0.5x", ""}) {
        CAPTURE(bad);
        const Parsed e = parse({"--render-scale", bad});
        CHECK(e.status == ParseStatus::Error);
        CHECK(names(e.error, "--render-scale"));
    }
}

TEST_CASE("--frames takes 0 (never stop) or more")
{
    CHECK(parse({"--frames", "120"}).options.maxFrames == 120);
    CHECK(parse({"--frames", "0"}).status == ParseStatus::Run);
    const Parsed e = parse({"--frames", "-1"});
    CHECK(e.status == ParseStatus::Error);
    CHECK(names(e.error, "--frames"));
}

TEST_CASE("an unknown option or a stray argument is an error that names it")
{
    const Parsed option = parse({"--fixed-step", "--bogus"});
    CHECK(option.status == ParseStatus::Error);
    CHECK(names(option.error, "--bogus"));

    const Parsed stray = parse({"stray"});
    CHECK(stray.status == ParseStatus::Error);
    CHECK(names(stray.error, "stray"));
}

TEST_CASE("an option without its value is an error that names it")
{
    for (const std::string_view option :
         {"--size", "--render-scale", "--karts", "--frames", "--script", "--telemetry", "--screenshot-dir"}) {
        CAPTURE(option);
        const Parsed e = parse({option});
        CHECK(e.status == ParseStatus::Error);
        CHECK(names(e.error, option));
    }
}

TEST_CASE("--help gives Help, wherever it is")
{
    CHECK(parse({"--help"}).status == ParseStatus::Help);
    CHECK(parse({"--fixed-step", "--help"}).status == ParseStatus::Help);
}

TEST_CASE("the test options set every field they name, and nothing else")
{
    const Parsed p = parse({"--fixed-step", "--frames", "120", "--script", "s.txt", "--telemetry", "t.jsonl",
                            "--screenshot-dir", "d", "--gl-debug", "--fullscreen"});
    REQUIRE(p.status == ParseStatus::Run);
    CHECK(p.options.fixedStep);
    CHECK(p.options.maxFrames == 120);
    CHECK(p.options.script == "s.txt");
    CHECK(p.options.telemetry == "t.jsonl");
    CHECK(p.options.screenshotDir == "d");
    CHECK(p.options.glDebug);
    CHECK(p.options.fullscreen);
    CHECK(p.options.width == 0);
    CHECK(p.options.karts == 8);
    CHECK(p.options.renderScale == 1.0f);
}

TEST_CASE("the help text lists every game option")
{
    const std::string_view help = kr::game::launchOptionsHelp();
    for (const std::string_view option : {"--size", "--fullscreen", "--render-scale", "--karts", "--fixed-step",
                                          "--gl-debug", "--frames", "--script", "--telemetry", "--screenshot-dir"}) {
        CAPTURE(option);
        CHECK(help.find(option) != std::string_view::npos);
    }
}
} // TEST_SUITE("game/launch-options")
