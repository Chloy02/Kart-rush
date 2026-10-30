// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Version.hpp"

#include <doctest/doctest.h>

TEST_CASE("version line names the product and version")
{
    CHECK(kr::core::versionLine() == "Kart Rush 0.1.0");
}
