// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The dedicated server's entry point. In M0 it only answers --version and --help.
#include "core/Version.hpp"
#include "cpucheck/CpuCheck.hpp"

#include <cstdio>
#include <string>
#include <string_view>

namespace {

// "kartrush-server". A function rather than a static std::string, so nothing
// can throw before main() starts.
std::string programName()
{
    return std::string(kr::core::kProductId) + "-server";
}

void printUsage()
{
    std::printf("Usage: %s [--version | --help]\n"
                "\n"
                "  --version  print the version and exit\n"
                "  --help     print this help and exit\n",
                programName().c_str());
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
    std::printf("%s: serves no network yet (M5); see --help\n", programName().c_str());
    return 0;
}
