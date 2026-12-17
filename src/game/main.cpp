// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's entry point. It answers --version, runs the headless tools (--handling-test, --bench-sim, --sim-match,
// --net-client, --compare-images), which never reach the game, and otherwise starts the game.
#include "bots/BotFactory.hpp"
#include "core/Version.hpp"
#include "cpucheck/CpuCheck.hpp"
#include "game/app/App.hpp"
#include "game/app/ImageCompare.hpp"
#include "game/app/LaunchOptions.hpp"
#include "game/app/Platform.hpp"
#include "net/tools/NetClient.hpp"
#include "net/tools/SimMatch.hpp"
#include "sim/tools/HeadlessTools.hpp"

#include <array>
#include <cstdio>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

constexpr std::string_view kProgram = kr::core::kProductId;

// A headless mode: its flag, and the tool that gets the arguments after the flag and returns the exit code.
struct HeadlessMode {
    std::string_view flag;
    int (*run)(std::span<const std::string_view> args);
};

// The bench, the match and the net client receive the real bots here (M4 D14, M5 D13): the tools below kr_bots never
// include bots/ (P10).
constexpr std::array<HeadlessMode, 5> kHeadlessModes{{
    {"--handling-test", &kr::sim::runHandlingTest},
    {"--bench-sim",
     [](std::span<const std::string_view> a) { return kr::sim::runSimBench(a, kr::bots::botFactory()); }},
    {"--sim-match",
     [](std::span<const std::string_view> a) { return kr::net::runSimMatch(a, kr::bots::botFactory()); }},
    {"--net-client",
     [](std::span<const std::string_view> a) { return kr::net::runNetClientMain(a, kr::bots::botFactory()); }},
    {"--compare-images", &kr::game::runCompareImages},
}};

void printUsage()
{
    const int name = static_cast<int>(kProgram.size());
    const std::string_view game = kr::game::launchOptionsHelp();
    std::printf("Usage: %.*s [OPTIONS]         play\n"
                "       %.*s MODE [ARGS...]    a headless mode\n"
                "       %.*s --version | --help\n"
                "\n"
                "%.*s"
                "\n"
                "Headless modes, with no window; the ARGS go to the mode:\n"
                "  --handling-test  run the handling scenarios and print the results as JSON\n"
                "  --bench-sim      time the simulation step; --bench-sim --bots --arena NAME times the bots on\n"
                "                   lava-isle, sky-docks or lock-yard\n"
                "  --sim-match      run a match over the loopback transport and print its statistics as JSON;\n"
                "                   --sim-match --help lists its options, --arena NAME among them\n"
                "  --net-client     join a room (or host one) with a bot driving, play one match and print a report\n"
                "                   as JSON; --net-client --help lists its options\n"
                "  --compare-images A.png B.png [--region x,y,w,h] [--exact]\n"
                "                   compare two screenshots under the goldens' tolerance and print the diff as JSON\n",
                name, kProgram.data(), name, kProgram.data(), name, kProgram.data(), static_cast<int>(game.size()),
                game.data());
}

} // namespace

int main(int argc, char** argv)
{
    // Keep: this call references CpuCheck.cpp's object, so the linker cannot drop its early constructor check.
    kr::cpucheck::requireSupportedCpu();
    kr::game::platform::attachParentConsole();
    const std::vector<std::string_view> args(argv + 1, argv + argc);
    const std::string_view option = args.empty() ? "" : args.front();
    if (option == "--version") {
        std::printf("%s\n", kr::core::versionLine().c_str());
        return 0;
    }
    for (const HeadlessMode& mode : kHeadlessModes) {
        if (option == mode.flag) {
            return mode.run(std::span(args).subspan(1));
        }
    }

    kr::game::LaunchOptions options;
    std::string error;
    switch (kr::game::parseLaunchOptions(args, options, error)) {
    case kr::game::ParseStatus::Help:
        printUsage();
        return 0;
    case kr::game::ParseStatus::Error:
        std::fprintf(stderr, "%.*s: %s (see --help)\n", static_cast<int>(kProgram.size()), kProgram.data(),
                     error.c_str());
        return 2;
    case kr::game::ParseStatus::Run:
        break;
    }
    kr::game::App app(std::move(options));
    return app.run();
}
