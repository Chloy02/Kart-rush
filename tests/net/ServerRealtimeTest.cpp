// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The match server on its own thread, on the wall clock (Task 20). These cases take real time, so they run only through
// ctest at an integration point where nothing else loads the machine (tests/support/Realtime.hpp). The virtual-time
// half of the server's cases is MatchServerTest.cpp.
#include "core/BuildFingerprint.hpp"
#include "net/Clock.hpp"
#include "net/model/Wire.hpp"
#include "net/server/MatchServer.hpp"
#include "net/server/MatchServerThread.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "net/transport/Transport.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/tools/ScriptedDriver.hpp"
#include "support/Realtime.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <memory>
#include <span>
#include <thread>
#include <vector>

using namespace kr::net;

TEST_SUITE("realtime/server") {
TEST_CASE("the server thread keeps 60 Hz on the steady clock, stops cleanly, and its figures are readable after")
{
    KR_REALTIME_ONLY();
#ifdef KR_SANITIZE
    constexpr int64_t kRunUs = 1'000'000; // the sanitizer build is Debug, Jolt included: no tick tolerance (M5)
#else
    constexpr int64_t kRunUs = 2'000'000;
#endif
    SteadyClock clock;
    LoopbackHub hub(clock);
    const std::unique_ptr<Transport> serverEnd = hub.listen();
    const std::unique_ptr<Transport> clientEnd = hub.connect();
    MatchConfig cfg;
    cfg.expectedSeats = 1; // the brain on seat 0 is the one seat: the match starts at once (m19)
    MatchServerThread thread(cfg, *serverEnd, clock);
    thread.setSeatBrain(
        0, [d = kr::sim::mixedDriverFor(0, kr::sim::Site::Open)](
               const kr::sim::WorldState& w, uint8_t seat, kr::sim::Tick t) mutable { return d.think(w, seat, t); });
    thread.start();

    const auto waitUntil = [&clock](auto&& done, int64_t timeoutUs) {
        const int64_t deadline = clock.nowUs() + timeoutUs;
        while (!done() && clock.nowUs() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return done();
    };
    // The Jolt world is built on the new thread before the first tick: measure from the first tick, not from start().
    REQUIRE(waitUntil([&] { return thread.tick() >= 1; }, 30'000'000));
    // A client says Hello as the match runs, so that there is a link to read after the stop.
    TransportEvent event;
    std::array<uint8_t, kMaxPacketPayload> bytes{};
    Hello hello;
    hello.buildFingerprint = kr::core::kBuildFingerprint;
    REQUIRE(clientEnd->send(0, Channel::Reliable, std::span<const uint8_t>(bytes).first(encode(hello, bytes))));
    [[maybe_unused]] bool welcomed = false;
    const int64_t first = clock.nowUs();
    const kr::sim::Tick firstTick = thread.tick();
    while (clock.nowUs() < first + kRunUs) {
        while (clientEnd->poll(event)) {
            welcomed = welcomed || (event.type == TransportEventType::Received &&
                                    peekType(event.packet.view()) == MessageType::Welcome);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    [[maybe_unused]] const int64_t elapsedUs = clock.nowUs() - first; // only the tolerance checks below use it
    const kr::sim::Tick ran = thread.tick() - firstTick;
    thread.stop();
    thread.stop(); // idempotent

    CHECK(thread.ownerThreadViolations() == 0);
    CHECK(ran > 0);
#ifndef KR_SANITIZE
    CHECK(welcomed);
    // 60 ticks a second: 120 after 2 s, to within 3 ticks.
    CHECK(static_cast<int64_t>(ran) >= elapsedUs * 60 / 1'000'000 - 3);
    CHECK(static_cast<int64_t>(ran) <= elapsedUs * 60 / 1'000'000 + 3);
    CHECK(elapsedUs >= 2'000'000);
    CHECK(thread.eventsDroppedInStep() == 0);
    const std::vector<ClientLinkStats> stats = thread.linkStats();
    REQUIRE(stats.size() == 1);
    CHECK(stats[0].seat == 1); // seat 0 is the brain's
    CHECK(stats[0].relays > 0);
    CHECK(stats[0].fullSnapshots + stats[0].skippedSnapshots + stats[0].deltaSnapshots > 0);
#endif
}
} // TEST_SUITE("realtime/server")
