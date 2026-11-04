// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// STUB (M1 Task 1a), replaced in Task 22a.
#include "net/tools/SimMatch.hpp"

#include "core/Log.hpp"

namespace kr::net {

int runSimMatch(std::span<const std::string_view> /*args*/)
{
    KR_LOG_ERROR("--sim-match: not implemented yet (M1 Task 22a)");
    return 3; // not implemented: apart from a tool's own failure (1) and a usage error (2)
}

} // namespace kr::net
