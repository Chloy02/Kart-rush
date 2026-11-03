// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's entry point. In M0 it only answers --version and --help; it never
// opens a window.
#include "core/Version.hpp"
#include "cpucheck/CpuCheck.hpp"

#include <cstdio>
#include <string_view>

namespace {

constexpr std::string_view kProgram = kr::core::kProductId;

void printUsage()
{
    std::printf("Usage: %.*s [--version | --help]\n"
                "\n"
                "  --version  print the version and exit\n"
                "  --help     print this help and exit\n",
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
    std::printf("%.*s: not implemented yet (M0)\n", static_cast<int>(kProgram.size()), kProgram.data());
    return 0;
}
