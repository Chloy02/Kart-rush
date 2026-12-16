// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Rule P11 (M5 D19): tests talk to localhost only. This file turns the loopback-only guard on for the whole test binary
// from a static initialiser, so it is on before main() and before any test case of any file opens a socket; nothing
// turns it off. Its cases prove the guard refuses every way out: a bind outside 127.0.0.0/8 (0.0.0.0 included), a
// send or a connect to such an address, a broadcast, and a name that resolves outside it.
#include "net/lobby/Discovery.hpp"
#include "net/transport/EnetTransport.hpp"
#include "net/transport/UdpSocket.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <memory>

using namespace kr::net;

namespace {

const bool kLoopbackOnly = (setLoopbackOnly(true), true);

// 192.0.2.1 (TEST-NET-1, RFC 5737): an address outside the machine that no test may reach.
NetAddress outside(uint16_t port)
{
    const std::array<uint8_t, 4> bytes = {192, 0, 2, 1};
    NetAddress a;
    std::memcpy(&a.hostBe, bytes.data(), bytes.size());
    a.port = port;
    return a;
}

} // namespace

TEST_SUITE("net/loopback-only") {
TEST_CASE("the test binary runs with the loopback-only guard on")
{
    CHECK(kLoopbackOnly);
    CHECK(loopbackOnly());
}

TEST_CASE("with the guard on, no socket binds, sends, connects or broadcasts outside 127.0.0.0/8")
{
    REQUIRE(loopbackOnly()); // never try the refusals below without it
    CHECK_FALSE(outside(1).loopback());
    CHECK(UdpSocket::open(anyAddress(0)) == nullptr);
    CHECK(UdpSocket::open(outside(0)) == nullptr);
    CHECK(UdpSocket::open(loopbackAddress(0), true) == nullptr); // no broadcast socket at all

    const std::unique_ptr<UdpSocket> socket = UdpSocket::open(loopbackAddress(0));
    REQUIRE(socket != nullptr);
    const std::array<uint8_t, 4> datagram = {1, 2, 3, 4};
    CHECK_FALSE(socket->sendTo(outside(47830), datagram));
    CHECK_FALSE(socket->sendTo(broadcastAddress(47830), datagram));
    CHECK_FALSE(socket->sendTo(anyAddress(47830), datagram));

    CHECK_FALSE(resolveAddress("192.0.2.1", 47831).has_value());
    CHECK_FALSE(resolveAddress("0.0.0.0", 47831).has_value());
    CHECK(resolveAddress("127.0.0.1", 47831).has_value());
    CHECK(resolveAddress("localhost", 47831).has_value());

    CHECK(EnetTransport::listen(anyAddress(0)) == nullptr);
    CHECK(EnetTransport::connect(outside(47831)) == nullptr);
    CHECK(DiscoveryBrowser::open(broadcastAddress(kDiscoveryPort)) == nullptr);
    CHECK(DiscoveryResponder::open(anyAddress(0)) == nullptr);
}

TEST_CASE("nothing turns the guard off once it is on")
{
    setLoopbackOnly(false);
    const bool stillOn = loopbackOnly();
    setLoopbackOnly(true); // whatever happened, the rest of the binary keeps the guard
    CHECK(stillOn);
}
} // TEST_SUITE("net/loopback-only")
