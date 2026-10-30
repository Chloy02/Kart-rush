// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Version.hpp"

namespace kr::core {

std::string versionLine()
{
    std::string line(kProductName);
    line += ' ';
    line += kVersion;
    return line;
}

} // namespace kr::core
