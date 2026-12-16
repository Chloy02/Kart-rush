// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Plain IPv4 UDP (ADR-004: IPv4 only) for LAN discovery and the netem relay, through ENet's socket API, so that ENet
// stays private to src/net/**/*.cpp and Winsock is set up the one way ENet does it. Also the process's ENet set-up
// (ensureEnet) and rule P11's guard, which EnetTransport applies too.
#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace kr::net {

struct NetAddress {
    uint32_t hostBe = 0; // network byte order, as ENetAddress::host
    uint16_t port = 0;
    [[nodiscard]] std::string toString() const; // "a.b.c.d:port"
    [[nodiscard]] bool loopback() const;        // 127.0.0.0/8
    auto operator<=>(const NetAddress&) const = default;
};

// "a.b.c.d", "localhost" or a DNS name (blocking: call it before play starts). nullopt when it fails, or when the
// loopback-only guard is on and the result is outside 127.0.0.0/8. With the guard on, only "a.b.c.d" and "localhost"
// resolve, so no test sends a DNS query.
[[nodiscard]] std::optional<NetAddress> resolveAddress(std::string_view host, uint16_t port);
[[nodiscard]] NetAddress anyAddress(uint16_t port);       // 0.0.0.0
[[nodiscard]] NetAddress loopbackAddress(uint16_t port);  // 127.0.0.1
[[nodiscard]] NetAddress broadcastAddress(uint16_t port); // 255.255.255.255

// Rule P11: tests talk to localhost only. The test binary turns the guard on from a static initialiser
// (tests/net/LoopbackOnlyTest.cpp), and nothing turns it off: once on, setLoopbackOnly(false) changes nothing. With it
// on, UdpSocket and EnetTransport refuse to bind outside 127.0.0.0/8 (0.0.0.0 included), to send or connect to such an
// address, and to broadcast. Production binaries never set it. Any thread.
void setLoopbackOnly(bool on);
[[nodiscard]] bool loopbackOnly();

// enet_initialize once per process (a function-local static, with enet_deinitialize at exit; review I5).
// UdpSocket::open and both EnetTransport factories call it, so WSAStartup runs on Windows before any socket. Any
// thread.
void ensureEnet();

// One non-blocking IPv4 UDP socket. Used by one thread at a time; it may be opened on one thread and handed to another.
class UdpSocket {
  public:
    // nullptr when the address cannot be bound, or the guard refuses it (0.0.0.0 included, and any broadcast socket).
    // Port 0: an ephemeral one. broadcast: the socket may send to 255.255.255.255.
    [[nodiscard]] static std::unique_ptr<UdpSocket> open(NetAddress bind, bool broadcast = false);
    ~UdpSocket();

    UdpSocket(const UdpSocket&) = delete;
    UdpSocket& operator=(const UdpSocket&) = delete;

    // One datagram. False when the guard refuses `to`, or the send fails or would block.
    [[nodiscard]] bool sendTo(NetAddress to, std::span<const uint8_t> datagram);
    // The next datagram's size (clipped to `into`: a longer one is cut, so give a buffer one byte larger than the
    // largest valid datagram to tell them apart), and its sender; nullopt when none is waiting.
    [[nodiscard]] std::optional<std::size_t> receive(std::span<uint8_t> into, NetAddress& from);
    [[nodiscard]] NetAddress local() const; // the bound address, with its real port

  private:
    struct Impl; // the ENet socket, kept out of this header
    explicit UdpSocket(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace kr::net
