// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// STUB (M1 Task 1a), replaced in Task 23.
#include "core/Log.hpp"
#include "sim/tools/HeadlessTools.hpp"

namespace kr::sim {

int runSimBench(std::span<const std::string_view> /*args*/)
{
    KR_LOG_ERROR("--bench-sim: not implemented yet (M1 Task 23)");
    return 3; // not implemented: apart from a tool's own failure (1) and a usage error (2)
}

} // namespace kr::sim
