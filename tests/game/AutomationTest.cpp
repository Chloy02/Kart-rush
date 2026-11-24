// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The parts of automation that need no window: reading a script, and the telemetry's JSON.
#include "game/app/Automation.hpp"

#include <doctest/doctest.h>
#include <string>
#include <string_view>
#include <vector>

using kr::game::ScriptCommand;

namespace {

struct Script {
    bool ok = false;
    std::vector<ScriptCommand> commands;
    std::string error;
};

Script parse(std::string_view text)
{
    Script s;
    s.ok = kr::game::parseScript(text, s.commands, s.error);
    return s;
}

} // namespace

TEST_SUITE("game/automation") {
TEST_CASE("the boot script: comments and blank lines are skipped, each command keeps its line")
{
    const Script s = parse("# the boot run\nwait 60\n\n  screenshot boot   # after 60 frames\nwait 59\nquit\n");
    REQUIRE(s.ok);
    REQUIRE(s.commands.size() == 4);
    CHECK(s.commands[0].op == "wait");
    CHECK(s.commands[0].frames == 60);
    CHECK(s.commands[0].line == 2);
    CHECK(s.commands[1].op == "screenshot");
    CHECK(s.commands[1].arg == "boot");
    CHECK(s.commands[1].line == 4);
    CHECK(s.commands[2].frames == 59);
    CHECK(s.commands[3].op == "quit");
    CHECK(s.commands[3].line == 6);
}

TEST_CASE("log keeps the rest of its line; CRLF line ends are read like LF")
{
    const Script s = parse("log  hello   there \r\nwait 0\r\n");
    REQUIRE(s.ok);
    REQUIRE(s.commands.size() == 2);
    CHECK(s.commands[0].op == "log");
    CHECK(s.commands[0].arg == "hello   there");
    CHECK(s.commands[1].frames == 0);
}

TEST_CASE("an unknown command fails the load, naming it and its line")
{
    const Script s = parse("wait 1\njump 3\n");
    CHECK_FALSE(s.ok);
    CHECK(s.error.find("line 2") != std::string::npos);
    CHECK(s.error.find("jump") != std::string::npos);
}

TEST_CASE("a bad argument fails the load")
{
    for (const std::string_view bad :
         {"wait", "wait -1", "wait x", "wait 5x", "wait 1 2", "screenshot", "screenshot a b", "quit now"}) {
        CAPTURE(bad);
        const Script s = parse(bad);
        CHECK_FALSE(s.ok);
        CHECK(s.error.find("line 1") != std::string::npos);
    }
}

TEST_CASE("an empty script is a valid one")
{
    const Script s = parse("# nothing to do\n\n");
    CHECK(s.ok);
    CHECK(s.commands.empty());
}

TEST_CASE("telemetry: a screen's fields are merged into the object they belong to")
{
    using kr::game::jsonMerge;
    CHECK(jsonMerge(R"({"frame":1})", "{}") == R"({"frame":1})");
    CHECK(jsonMerge(R"({"frame":1})", " { } ") == R"({"frame":1})");
    CHECK(jsonMerge(R"({"frame":1,"t":0.0167})", R"({"synced":true,"seat":0})") ==
          R"({"frame":1,"t":0.0167,"synced":true,"seat":0})");
    CHECK(jsonMerge("{}", R"({"seat":0})") == R"({"seat":0})");
}

TEST_CASE("telemetry: a string is quoted, with quotes, backslashes and control characters escaped")
{
    using kr::game::jsonString;
    CHECK(jsonString("llvmpipe (LLVM 19.1.1, 256 bits)") == R"x("llvmpipe (LLVM 19.1.1, 256 bits)")x");
    CHECK(jsonString("a\"b\\c\nd") == "\"a\\\"b\\\\c\\u000ad\"");
    CHECK(jsonString(std::string_view("\x01\x1f", 2)) == "\"\\u0001\\u001f\"");
    CHECK(jsonString("") == R"("")");
}
} // TEST_SUITE("game/automation")
