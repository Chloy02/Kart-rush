// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/app/LaunchOptions.hpp"

#include "game/render/Renderer.hpp"
#include "sim/tools/BotHook.hpp"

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
    CHECK(p.options.vsync);
    CHECK(p.options.seconds == 0.0f);
    CHECK_FALSE(p.options.autodrive);
    CHECK(p.options.frameReport.empty());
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

TEST_CASE("--seconds takes 0 (never stop) to a day, as a decimal")
{
    CHECK(parse({"--seconds", "5"}).options.seconds == 5.0f);
    CHECK(parse({"--seconds", "0.5"}).options.seconds == 0.5f);
    CHECK(parse({"--seconds", "0"}).status == ParseStatus::Run);
    CHECK(parse({"--seconds", "86400"}).status == ParseStatus::Run);
    for (const std::string_view bad : {"-1", "86401", "1e30", "nan", "inf", "abc", "5s", ""}) {
        CAPTURE(bad);
        const Parsed e = parse({"--seconds", bad});
        CHECK(e.status == ParseStatus::Error);
        CHECK(names(e.error, "--seconds"));
    }
}

TEST_CASE("--no-vsync, --autodrive and --frame-report FILE")
{
    const Parsed p = parse({"--no-vsync", "--autodrive", "--frame-report", "report.json"});
    REQUIRE(p.status == ParseStatus::Run);
    CHECK_FALSE(p.options.vsync);
    CHECK(p.options.autodrive);
    CHECK(p.options.frameReport == "report.json");
    CHECK(parse({"--frame-report"}).status == ParseStatus::Error);
}

TEST_CASE(
    "the frame limit: --frames, and --seconds as 60 frames a second under --fixed-step; the smaller wins; 0 never")
{
    using kr::game::frameLimit;
    CHECK(frameLimit(parse({}).options) == 0);
    CHECK(frameLimit(parse({"--frames", "120"}).options) == 120);
    CHECK(frameLimit(parse({"--fixed-step", "--seconds", "5"}).options) == 300);
    CHECK(frameLimit(parse({"--fixed-step", "--seconds", "0.1"}).options) == 6); // 0.1f x 60 is just over 6
    CHECK(frameLimit(parse({"--fixed-step", "--seconds", "0.001"}).options) == 1);
    CHECK(frameLimit(parse({"--fixed-step", "--seconds", "5", "--frames", "100"}).options) == 100);
    CHECK(frameLimit(parse({"--fixed-step", "--seconds", "1", "--frames", "100"}).options) == 60);
    CHECK(frameLimit(parse({"--fixed-step", "--seconds", "0"}).options) == 0);
    // In real time --seconds is wall-clock time, which App watches: it makes no frame count.
    CHECK(frameLimit(parse({"--seconds", "5"}).options) == 0);
    CHECK(frameLimit(parse({"--seconds", "5", "--frames", "100"}).options) == 100);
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
    for (const std::string_view option : {"--size", "--render-scale", "--karts", "--frames", "--seconds", "--script",
                                          "--telemetry", "--screenshot-dir", "--frame-report"}) {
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
    CHECK(p.options.vsync);
    CHECK(p.options.seconds == 0.0f);
    CHECK_FALSE(p.options.autodrive);
    CHECK(p.options.frameReport.empty());
}

TEST_CASE("the render settings carry --render-scale, and keep D12's defaults for the rest: 2048 shadows, FXAA")
{
    const kr::game::RenderSettings defaults = kr::game::renderSettingsFrom(parse({}).options);
    CHECK(defaults.renderScale == 1.0f);
    CHECK(defaults.shadowMapSize == 2048);
    CHECK(defaults.shadows);
    CHECK(defaults.fxaa);
    CHECK(kr::game::renderSettingsFrom(parse({"--render-scale", "0.75"}).options).renderScale == 0.75f);
}

TEST_CASE("the help text lists every game option")
{
    const std::string_view help = kr::game::launchOptionsHelp();
    for (const std::string_view option :
         {"--size", "--fullscreen", "--render-scale", "--karts", "--no-vsync", "--gl-debug", "--fixed-step", "--frames",
          "--seconds", "--autodrive", "--script", "--telemetry", "--screenshot-dir", "--frame-report"}) {
        CAPTURE(option);
        CHECK(help.find(option) != std::string_view::npos);
    }
}

TEST_CASE("the help text lists every script command")
{
    const std::string_view help = kr::game::launchOptionsHelp();
    for (const std::string_view command :
         {"wait ", "wait-synced", "press", "release", "tap", "screenshot", "log", "quit"}) {
        CAPTURE(command);
        CHECK(help.find(command) != std::string_view::npos);
    }
}

TEST_CASE("M3: --no-audio, --armed-karts and --match-seconds N, 10 to 600 (default 180)")
{
    const Parsed defaults = parse({});
    REQUIRE(defaults.status == ParseStatus::Run);
    CHECK_FALSE(defaults.options.noAudio);
    CHECK_FALSE(defaults.options.armedKarts);
    CHECK(defaults.options.matchSeconds == 180);

    const Parsed p = parse({"--no-audio", "--armed-karts", "--match-seconds", "30"});
    REQUIRE(p.status == ParseStatus::Run);
    CHECK(p.options.noAudio);
    CHECK(p.options.armedKarts);
    CHECK(p.options.matchSeconds == 30);
    CHECK(p.options.karts == 8); // and nothing else
    CHECK_FALSE(p.options.autodrive);

    CHECK(parse({"--match-seconds", "10"}).options.matchSeconds == 10);
    CHECK(parse({"--match-seconds", "600"}).options.matchSeconds == 600);
    for (const std::string_view bad : {"5", "9", "601", "-30", "30s", "", "1.5"}) {
        CAPTURE(bad);
        const Parsed e = parse({"--match-seconds", bad});
        CHECK(e.status == ParseStatus::Error);
        CHECK(names(e.error, "--match-seconds"));
    }
    const Parsed missing = parse({"--match-seconds"});
    CHECK(missing.status == ParseStatus::Error);
    CHECK(names(missing.error, "--match-seconds"));

    const std::string_view help = kr::game::launchOptionsHelp();
    for (const std::string_view option : {"--no-audio", "--armed-karts", "--match-seconds"}) {
        CAPTURE(option);
        CHECK(help.find(option) != std::string_view::npos);
    }
}

TEST_CASE("M4 D13: bots by default at normal; --bot-skill easy|normal|hard; --scripted-karts, which --armed-karts "
          "implies")
{
    using kr::sim::BotLevel;
    const Parsed defaults = parse({});
    REQUIRE(defaults.status == ParseStatus::Run);
    CHECK(defaults.options.botLevel == BotLevel::Normal);
    CHECK_FALSE(defaults.options.scriptedKarts);

    CHECK(parse({"--bot-skill", "easy"}).options.botLevel == BotLevel::Easy);
    CHECK(parse({"--bot-skill", "normal"}).options.botLevel == BotLevel::Normal);
    CHECK(parse({"--bot-skill", "hard"}).options.botLevel == BotLevel::Hard);
    for (const std::string_view bad : {"medium", "Hard", "EASY", " easy", "1", ""}) {
        CAPTURE(bad);
        const Parsed e = parse({"--bot-skill", bad});
        CHECK(e.status == ParseStatus::Error);
        CHECK(names(e.error, "--bot-skill"));
    }
    const Parsed missing = parse({"--bot-skill"});
    CHECK(missing.status == ParseStatus::Error);
    CHECK(names(missing.error, "--bot-skill"));

    const Parsed scripted = parse({"--scripted-karts"});
    REQUIRE(scripted.status == ParseStatus::Run);
    CHECK(scripted.options.scriptedKarts);
    CHECK_FALSE(scripted.options.armedKarts); // idle scripted karts: M3's default

    const Parsed armed = parse({"--armed-karts"});
    REQUIRE(armed.status == ParseStatus::Run);
    CHECK(armed.options.armedKarts);
    CHECK(armed.options.scriptedKarts);

    const std::string_view help = kr::game::launchOptionsHelp();
    for (const std::string_view option : {"--bot-skill", "--scripted-karts"}) {
        CAPTURE(option);
        CHECK(help.find(option) != std::string_view::npos);
    }
}
TEST_CASE("M5 D21: --host, --join, --name, --port, --password and --bind; the defaults, with --bind 0.0.0.0 (B3)")
{
    const Parsed defaults = parse({});
    REQUIRE(defaults.status == ParseStatus::Run);
    CHECK_FALSE(defaults.options.host);
    CHECK_FALSE(defaults.options.join);
    CHECK(defaults.options.joinAddress.empty());
    CHECK(defaults.options.name == "PLAYER");
    CHECK(defaults.options.port == 47831);
    CHECK(defaults.options.password.empty());
    CHECK(defaults.options.bind == "0.0.0.0"); // the game's; every test and smoke binds 127.0.0.1 (B3)

    const Parsed host =
        parse({"--host", "--bind", "127.0.0.1", "--port", "0", "--name", "alice", "--password", "pw", "--autodrive"});
    REQUIRE(host.status == ParseStatus::Run);
    CHECK(host.options.host);
    CHECK_FALSE(host.options.join);
    CHECK(host.options.bind == "127.0.0.1");
    CHECK(host.options.port == 0); // an ephemeral port: the host smoke's
    CHECK(host.options.name == "alice");
    CHECK(host.options.password == "pw");
    CHECK(host.options.autodrive);
    CHECK(parse({"--port", "65535"}).options.port == 65535);
    CHECK(parse({"--password", std::string(32, 'p')}).status == ParseStatus::Run);
    CHECK(parse({"--name", std::string(16, 'n')}).status == ParseStatus::Run);

    for (const std::string_view bad : {"-1", "65536", "port", "80x", ""}) {
        CAPTURE(bad);
        const Parsed e = parse({"--port", bad});
        CHECK(e.status == ParseStatus::Error);
        CHECK(names(e.error, "--port"));
    }
    const std::string longPassword(33, 'p'), longName(17, 'n'); // kPasswordBytes and kNameBytes, plus one
    CHECK(names(parse({"--password", longPassword}).error, "--password"));
    CHECK(parse({"--password", longPassword}).error.find(longPassword) ==
          std::string::npos); // never echoed (M5 review)
    CHECK(names(parse({"--name", longName}).error, "--name"));
    for (const std::string_view option : {"--name", "--port", "--password", "--bind"}) {
        CAPTURE(option);
        const Parsed e = parse({option});
        CHECK(e.status == ParseStatus::Error);
        CHECK(names(e.error, option));
    }
}

TEST_CASE("M5 D21: --join takes an optional ADDRESS[:PORT]: none is the LAN list, and a port in it beats --port")
{
    const Parsed lan = parse({"--join"});
    REQUIRE(lan.status == ParseStatus::Run);
    CHECK(lan.options.join);
    CHECK(lan.options.joinAddress.empty());

    const Parsed lanNamed = parse({"--join", "--name", "bob"}); // an option after --join is not its address
    REQUIRE(lanNamed.status == ParseStatus::Run);
    CHECK(lanNamed.options.joinAddress.empty());
    CHECK(lanNamed.options.name == "bob");

    const Parsed address = parse({"--join", "192.168.1.5"});
    REQUIRE(address.status == ParseStatus::Run);
    CHECK(address.options.joinAddress == "192.168.1.5");
    CHECK(address.options.port == 47831);

    const Parsed withPort = parse({"--port", "4000", "--join", "kart.example:5000"});
    REQUIRE(withPort.status == ParseStatus::Run);
    CHECK(withPort.options.joinAddress == "kart.example");
    CHECK(withPort.options.port == 5000);
    CHECK(parse({"--join", "kart.example:5000", "--port", "4000"}).options.port == 5000);
    CHECK(parse({"--join", "10.0.0.2", "--port", "4000"}).options.port == 4000);

    for (const std::string_view bad : {"host:", "host:0", "host:65536", "host:x", ":5000", "a:1:2"}) {
        CAPTURE(bad);
        const Parsed e = parse({"--join", bad});
        CHECK(e.status == ParseStatus::Error);
        CHECK(names(e.error, "--join"));
    }
}

TEST_CASE("M5 D21: --host needs real time and is not --join: with --fixed-step or with --join it is an error")
{
    for (const Parsed& e : {parse({"--host", "--fixed-step"}), parse({"--fixed-step", "--host"}),
                            parse({"--host", "--join"}), parse({"--join", "10.0.0.2", "--host"})}) {
        CHECK(e.status == ParseStatus::Error);
        CHECK(names(e.error, "--host"));
    }
    CHECK(parse({"--join", "--fixed-step"}).status == ParseStatus::Run); // only hosting needs the wall clock
}

TEST_CASE("M5 D21: the help text lists the online options (re-pinned: Task 9 adds them)")
{
    const std::string_view help = kr::game::launchOptionsHelp();
    for (const std::string_view option : {"--host", "--join [ADDRESS[:PORT]]", "--name", "--port", "--password",
                                          "--bind", "47830", "47831", "0.0.0.0"}) {
        CAPTURE(option);
        CHECK(help.find(option) != std::string_view::npos);
    }
}
TEST_CASE("v1.1 P0-4: --arena proving-grounds still parses, and the help names Lava Isle as practice's default")
{
    const Parsed p = parse({"--practice", "--arena", "proving-grounds"});
    REQUIRE(p.status == ParseStatus::Run);
    CHECK(p.options.arena == kr::sim::ArenaId::ProvingGrounds);
    const std::string_view help = kr::game::launchOptionsHelp();
    CHECK(help.find("(default lava-isle)") != std::string_view::npos);
    CHECK(help.find("default proving-grounds") == std::string_view::npos);
}
} // TEST_SUITE("game/launch-options")
