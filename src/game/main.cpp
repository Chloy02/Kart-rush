// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's entry point. It answers --version and --help, and runs the headless
// tools (--handling-test, --bench-sim, --sim-match); it never opens a window yet.
#include "core/Version.hpp"
#include "cpucheck/CpuCheck.hpp"
#include "net/tools/SimMatch.hpp"
#include "sim/tools/HeadlessTools.hpp"

#include <array>
#include <cstdio>
#include <span>
#include <string_view>
#include <vector>

namespace {

constexpr std::string_view kProgram = kr::core::kProductId;

// A headless mode: its flag, and the tool that gets the arguments after the flag and returns the exit code.
struct HeadlessMode {
    std::string_view flag;
    int (*run)(std::span<const std::string_view> args);
};

constexpr std::array<HeadlessMode, 3> kHeadlessModes{{
    {"--handling-test", &kr::sim::runHandlingTest},
    {"--bench-sim", &kr::sim::runSimBench},
    {"--sim-match", &kr::net::runSimMatch},
}};

void printUsage()
{
    std::printf("Usage: %.*s [--version | --help | MODE [ARGS...]]\n"
                "\n"
                "  --version        print the version and exit\n"
                "  --help           print this help and exit\n"
                "\n"
                "Headless modes, with no window; the ARGS go to the mode:\n"
                "  --handling-test  run the handling scenarios and print the results as JSON\n"
                "  --bench-sim      time the simulation step\n"
                "  --sim-match      run a match over the loopback transport and print its statistics as JSON\n",
                static_cast<int>(kProgram.size()), kProgram.data());
}

} // namespace

int main(int argc, char** argv)
{
    // Keep: this call references CpuCheck.cpp's object, so the linker cannot drop its early constructor check.
    kr::cpucheck::requireSupportedCpu();
    const std::string_view option = argc > 1 ? argv[1] : "";
    if (option == "--version") {
        std::printf("%s\n", kr::core::versionLine().c_str());
        return 0;
    }
    if (option == "--help") {
        printUsage();
        return 0;
    }
    for (const HeadlessMode& mode : kHeadlessModes) {
        if (option == mode.flag) {
            const std::vector<std::string_view> args(argv + 2, argv + argc);
            return mode.run(args);
        }
    }
    std::printf("%.*s: no window yet (M2); see --help\n", static_cast<int>(kProgram.size()), kProgram.data());
    return 0;
}
