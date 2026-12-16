// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Version.hpp"

#include <doctest/doctest.h>

TEST_SUITE("core/version") {
TEST_CASE("version line names the product and version")
{
    CHECK(kr::core::versionLine() == "Kart Rush 1.0.0");
}

TEST_CASE("the product folder is KartRush")
{
    // CMakeLists.txt sets it (KR_PRODUCT_FOLDER) and Version.hpp carries it into the code. Renaming the product is
    // a deliberate act, so it changes this line too; the Windows data folder follows it (see PathsTest.cpp).
    CHECK(kr::core::kProductFolder == "KartRush");
}
} // TEST_SUITE("core/version")
