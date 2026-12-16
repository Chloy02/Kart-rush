// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The dedicated server's entry point: the CPU check, then runServer (net/tools/ServerOptions.hpp, M5 D12), which is
// the whole program, with the real bots (P10: kr_net never makes them).
#include "bots/BotFactory.hpp"
#include "cpucheck/CpuCheck.hpp"
#include "net/tools/ServerOptions.hpp"

#include <string_view>
#include <vector>

int main(int argc, char** argv)
{
    // Keep: this call references CpuCheck.cpp's object, so the linker cannot drop its early constructor check.
    kr::cpucheck::requireSupportedCpu();
    const std::vector<std::string_view> args(argv + 1, argv + argc);
    return kr::net::runServer(args, kr::bots::botFactory());
}
