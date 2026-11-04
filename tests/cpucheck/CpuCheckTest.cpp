// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The CPU check has to be right on CPUs the test machine is not, so its decisions are tested
// with injected flags (CPU features, a console). The failure path is run for real, in a child process.
//
// requireSupportedCpu has no case of its own: it also runs before main() (see CpuCheck.cpp), so on a
// CPU that lacked the features this program would have ended before the first case, and a case that
// only calls it, checking that it returns, could never fail.
#include "cpucheck/CpuCheck.hpp"

#include "core/Version.hpp"

#include <doctest/doctest.h>
#include <optional>
#include <string>

#ifndef _WIN32
#include <cerrno>
#include <cstdio>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

using kr::cpucheck::missingFeatures;
using kr::cpucheck::shouldShowDialog;

TEST_SUITE("cpucheck/cpucheck") {
TEST_CASE("a CPU with every required feature is accepted")
{
    CHECK(missingFeatures({true, true}) == std::nullopt);
}

// doctest cannot print a std::optional, so these cases compare the string inside it: a failure
// then shows what came back, and "(nothing missing)" if nothing did.
TEST_CASE("a CPU without SSE4.2 is told so")
{
    CHECK(missingFeatures({false, true}).value_or("(nothing missing)") == "SSE4.2");
}

TEST_CASE("a CPU without POPCNT is told so")
{
    CHECK(missingFeatures({true, false}).value_or("(nothing missing)") == "POPCNT");
}

TEST_CASE("a CPU with neither feature is told both, in a fixed order")
{
    CHECK(missingFeatures({false, false}).value_or("(nothing missing)") == "SSE4.2, POPCNT");
}

TEST_CASE("a message box is shown only when the process has no console")
{
    // A console already shows the text; a modal box there would hold up a script or a server.
    CHECK(shouldShowDialog(false));
    CHECK_FALSE(shouldShowDialog(true));
}

TEST_CASE("the CPU running the tests has both required features")
{
    // Jolt, linked into this very program, is built for them; a machine without them
    // cannot run the suite at all.
    const kr::cpucheck::CpuFeatures features = kr::cpucheck::detectCpuFeatures();
    CHECK(features.sse42);
    CHECK(features.popcnt);
}

#ifndef _WIN32
namespace {

struct ChildRun {
    int exitCode = -1; // stays -1 unless the child exited by itself
    std::string stderrText;
};

// failUnsupportedCpu ends the process, so it runs in a forked child, and this reports how
// the child ended and what it wrote to stderr. Windows has no fork(), so the Wine run of
// this suite skips the two cases that use it.
ChildRun runFailUnsupportedCpuInChild(const std::string& missing)
{
    int pipeFds[2];
    REQUIRE(pipe(pipeFds) == 0);
    // Anything the parent has buffered must not be written a second time by the child.
    std::fflush(nullptr);
    const pid_t child = fork();
    REQUIRE(child >= 0);
    if (child == 0) {
        dup2(pipeFds[1], STDERR_FILENO);
        close(pipeFds[0]);
        close(pipeFds[1]);
        kr::cpucheck::failUnsupportedCpu(missing);
    }

    close(pipeFds[1]);
    ChildRun run;
    char buffer[256];
    for (;;) {
        const ssize_t got = read(pipeFds[0], buffer, sizeof buffer);
        if (got > 0) {
            run.stderrText.append(buffer, static_cast<std::size_t>(got));
        } else if (got == 0 || errno != EINTR) {
            break;
        }
    }
    close(pipeFds[0]);

    int status = 0;
    REQUIRE(waitpid(child, &status, 0) == child);
    if (WIFEXITED(status)) {
        run.exitCode = WEXITSTATUS(status);
    }
    return run;
}

} // namespace

TEST_CASE("an unsupported CPU ends the program with exit code 2")
{
    const ChildRun run = runFailUnsupportedCpuInChild("SSE4.2, POPCNT");
    CHECK(run.exitCode == 2);
}

TEST_CASE("an unsupported CPU gets a message that names the game and the missing features")
{
    const ChildRun run = runFailUnsupportedCpuInChild("SSE4.2, POPCNT");
    CAPTURE(run.stderrText);
    CHECK(run.stderrText.find(kr::core::kProductName) != std::string::npos);
    CHECK(run.stderrText.find("SSE4.2, POPCNT") != std::string::npos);
}
#endif
} // TEST_SUITE("cpucheck/cpucheck")
