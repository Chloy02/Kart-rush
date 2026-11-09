// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Shared by the tests of the loopback transport (LoopbackTransportTest.cpp, LoopbackDisconnectTest.cpp): link
// conditions, numbered payloads, polling an end, and a client joined to a server on a clock the test moves. A test
// includes it as "support/LoopbackTestSupport.hpp".
//
// No TEST_CASE lives here: each ctest test runs one file's cases (--source-file), and a case defined in a header would
// be attributed to whichever file included it.
#pragma once

#include "net/Clock.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "net/transport/Transport.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <memory>
#include <vector>

namespace kr::test {

inline net::LinkConditions conditions(uint32_t latencyUs, uint32_t jitterUs = 0, uint16_t lossPerMille = 0,
                                      uint64_t seed = 1)
{
    return net::LinkConditions{latencyUs, jitterUs, lossPerMille, seed};
}

// A payload of `size` bytes (at least four) that starts with `index`, little-endian.
inline std::vector<uint8_t> numbered(uint32_t index, std::size_t size = sizeof(uint32_t))
{
    std::vector<uint8_t> bytes(std::max(size, sizeof(uint32_t)), 0xA5);
    for (std::size_t i = 0; i < sizeof(uint32_t); ++i) {
        bytes[i] = static_cast<uint8_t>(index >> (8 * i));
    }
    return bytes;
}

inline uint32_t indexOf(const net::Packet& packet)
{
    const auto bytes = packet.view();
    REQUIRE(bytes.size() >= sizeof(uint32_t));
    uint32_t index = 0;
    for (std::size_t i = 0; i < sizeof(uint32_t); ++i) {
        index |= static_cast<uint32_t>(bytes[i]) << (8 * i);
    }
    return index;
}

// The next event on `end`, which must have one due.
inline net::TransportEvent nextEvent(net::Transport& end)
{
    net::TransportEvent event;
    REQUIRE(end.poll(event));
    return event;
}

// Whether anything is due on `end`; consumes it.
inline bool anythingDue(net::Transport& end)
{
    net::TransportEvent event;
    return end.poll(event);
}

// The indices of the packets due on `end`, in the order poll() hands them over. Connect and disconnect events are
// skipped.
inline std::vector<uint32_t> drain(net::Transport& end)
{
    std::vector<uint32_t> indices;
    net::TransportEvent event;
    while (end.poll(event)) {
        if (event.type == net::TransportEventType::Received) {
            indices.push_back(indexOf(event.packet));
        }
    }
    return indices;
}

// A client joined to a server over one link, on a clock the test moves. The clock is declared first so it outlives
// the endpoints, whose destructors read it.
struct Pair {
    net::ManualClock clock;
    net::LoopbackHub hub{clock};
    std::unique_ptr<net::Transport> server = hub.listen();
    std::unique_ptr<net::Transport> client;

    Pair(const net::LinkConditions& up, const net::LinkConditions& down) : client(hub.connect(up, down)) {}

    // Moves the clock on by `us` and takes both ends' Connected events, which must be due by then.
    void settle(int64_t us)
    {
        clock.advanceUs(us);
        CHECK(nextEvent(*server).type == net::TransportEventType::Connected);
        CHECK(nextEvent(*client).type == net::TransportEventType::Connected);
    }
};

} // namespace kr::test
