// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Practice's local match in real time: the server on its own thread and the wall clock, and this thread pumping the
// client once a frame, as the game does. These cases take real time, so they run only through ctest at an integration
// point where nothing else loads the machine (tests/support/Realtime.hpp). The virtual-time cases are
// LocalMatchTest.cpp.
#include "game/app/LocalMatch.hpp"
#include "net/client/PredictedClient.hpp"
#include "sim/SimTypes.hpp"
#include "support/Realtime.hpp"

#include <chrono>
#include <doctest/doctest.h>
#include <thread>

using kr::game::LocalMatch;
using kr::game::LocalMatchConfig;

TEST_SUITE("realtime/local-match") {
TEST_CASE("real time, 2 karts: the server thread's match syncs the client within 2 s of wall time, and stops cleanly "
          "with no owner-thread violations")
{
    KR_REALTIME_ONLY();
#ifdef KR_SANITIZE
    constexpr auto kRun = std::chrono::seconds(1); // the sanitizer build is Debug, Jolt included: completion only (M1)
#else
    constexpr auto kRun = std::chrono::seconds(2);
#endif
    LocalMatchConfig cfg;
    cfg.karts = 2;
    cfg.virtualTime = false;
    LocalMatch match(cfg);
    match.setLocalInput(kr::sim::InputCmd{0, 127, 0, 0});
    const auto end = std::chrono::steady_clock::now() + kRun;
    while (std::chrono::steady_clock::now() < end) {
        match.pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(16)); // about a frame at 60 Hz
    }
    [[maybe_unused]] const bool synced = match.client().synced();
    [[maybe_unused]] const bool active = synced && match.client().predicted().karts[0].active == 1;
    match.stop();
    match.stop(); // idempotent

    CHECK(match.clientOwnerThreadViolations() == 0);
    CHECK(match.serverOwnerThreadViolations() == 0);
#ifndef KR_SANITIZE
    CHECK(synced);
    CHECK(active);
#endif
}
} // TEST_SUITE("realtime/local-match")
