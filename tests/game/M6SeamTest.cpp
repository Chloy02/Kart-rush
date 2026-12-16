// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M6's post-M5 seams (Task 17): --practice and --arena NAME parse; Tasks 18 and 19 give them their effect.
#include "game/app/LaunchOptions.hpp"
#include "sim/world/Arenas.hpp"

#include <doctest/doctest.h>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

using kr::game::LaunchOptions;
using kr::game::ParseStatus;
using kr::sim::ArenaId;

namespace {

struct Parsed {
    ParseStatus status = ParseStatus::Error;
    LaunchOptions options;
    std::string error;
};

Parsed parse(std::initializer_list<std::string_view> args)
{
    const std::vector<std::string_view> list(args);
    Parsed p;
    p.status = kr::game::parseLaunchOptions(list, p.options, p.error);
    return p;
}

} // namespace

TEST_SUITE("game/m6-seams") {
TEST_CASE("--practice parses; without it, no practice and no arena")
{
    const Parsed none = parse({});
    REQUIRE(none.status == ParseStatus::Run);
    CHECK_FALSE(none.options.practice);
    CHECK_FALSE(none.options.arena.has_value());

    const Parsed p = parse({"--practice"});
    REQUIRE(p.status == ParseStatus::Run);
    CHECK(p.options.practice);
}

TEST_CASE("--arena takes each arena's kebab name, as the lobby's arena table spells it")
{
    const Parsed p = parse({"--practice", "--arena", "lava-isle"});
    REQUIRE(p.status == ParseStatus::Run);
    REQUIRE(p.options.arena.has_value());
    CHECK(*p.options.arena == ArenaId::LavaIsle);
    CHECK(parse({"--arena", "sky-docks"}).options.arena == ArenaId::SkyDocks);
    CHECK(parse({"--arena", "proving-grounds"}).options.arena == ArenaId::ProvingGrounds);
}

TEST_CASE("--arena with a name no arena has, or with none, is an error naming --arena")
{
    for (const std::string_view bad : {"lava_isle", "Lava-Isle", "lava", "volcano", ""}) {
        CAPTURE(bad);
        const Parsed e = parse({"--arena", bad});
        CHECK(e.status == ParseStatus::Error);
        CHECK(e.error.find("--arena") != std::string::npos);
    }
    const Parsed missing = parse({"--arena"});
    CHECK(missing.status == ParseStatus::Error);
    CHECK(missing.error.find("--arena") != std::string::npos);
}

TEST_CASE("the help text lists --practice and --arena")
{
    const std::string_view help = kr::game::launchOptionsHelp();
    CHECK(help.find("--practice") != std::string_view::npos);
    CHECK(help.find("--arena NAME") != std::string_view::npos);
}
} // TEST_SUITE("game/m6-seams")
