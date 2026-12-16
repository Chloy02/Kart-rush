// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/transport/UdpSocket.hpp"

#include "core/Log.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <enet/enet.h>
#include <utility>
#include <vector>

namespace kr::net {

namespace {

std::atomic<bool> gLoopbackOnly{false};

// The largest UDP payload over IPv4: a datagram is received whole into a buffer this big, then clipped.
constexpr std::size_t kMaxDatagramBytes = 65'507;

NetAddress fromBytes(std::array<uint8_t, 4> bytes, uint16_t port)
{
    NetAddress a;
    std::memcpy(&a.hostBe, bytes.data(), bytes.size());
    a.port = port;
    return a;
}

std::array<uint8_t, 4> bytesOf(const NetAddress& a)
{
    std::array<uint8_t, 4> bytes{};
    std::memcpy(bytes.data(), &a.hostBe, bytes.size());
    return bytes;
}

ENetAddress toEnet(const NetAddress& a)
{
    ENetAddress e{};
    e.host = a.hostBe;
    e.port = a.port;
    return e;
}

// P11: what the guard lets a socket touch.
bool allowed(const NetAddress& a)
{
    return !loopbackOnly() || a.loopback();
}

} // namespace

std::string NetAddress::toString() const
{
    const std::array<uint8_t, 4> b = bytesOf(*this);
    return std::to_string(b[0]) + '.' + std::to_string(b[1]) + '.' + std::to_string(b[2]) + '.' + std::to_string(b[3]) +
           ':' + std::to_string(port);
}

bool NetAddress::loopback() const
{
    return bytesOf(*this)[0] == 127;
}

NetAddress anyAddress(uint16_t port)
{
    return fromBytes({0, 0, 0, 0}, port);
}

NetAddress loopbackAddress(uint16_t port)
{
    return fromBytes({127, 0, 0, 1}, port);
}

NetAddress broadcastAddress(uint16_t port)
{
    return fromBytes({255, 255, 255, 255}, port);
}

std::optional<NetAddress> resolveAddress(std::string_view host, uint16_t port)
{
    if (host == "localhost") {
        return loopbackAddress(port);
    }
    if (host.empty()) {
        return std::nullopt;
    }
    ensureEnet();
    const std::string name(host);
    ENetAddress e{};
    // With the guard on, a dotted address only: a name would send a DNS query off the machine (P11).
    const int status =
        loopbackOnly() ? enet_address_set_host_ip(&e, name.c_str()) : enet_address_set_host(&e, name.c_str());
    if (status != 0) {
        return std::nullopt;
    }
    NetAddress a;
    a.hostBe = e.host;
    a.port = port;
    if (!allowed(a)) {
        return std::nullopt;
    }
    return a;
}

void setLoopbackOnly(bool on)
{
    if (on) {
        gLoopbackOnly = true; // one way: nothing turns the guard off
    }
}

bool loopbackOnly()
{
    return gLoopbackOnly;
}

void ensureEnet()
{
    static const bool ready = [] {
        if (enet_initialize() != 0) {
            KR_LOG_ERROR("network: enet_initialize failed; no socket will open");
            return false;
        }
        std::atexit(enet_deinitialize);
        return true;
    }();
    static_cast<void>(ready);
}

struct UdpSocket::Impl {
    ENetSocket socket = ENET_SOCKET_NULL;
    NetAddress local;
    std::vector<uint8_t> scratch = std::vector<uint8_t>(kMaxDatagramBytes);
};

std::unique_ptr<UdpSocket> UdpSocket::open(NetAddress bind, bool broadcast)
{
    if (loopbackOnly() && (broadcast || !bind.loopback())) {
        return nullptr;
    }
    ensureEnet();
    auto impl = std::make_unique<Impl>();
    impl->socket = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    if (impl->socket == ENET_SOCKET_NULL) {
        return nullptr;
    }
    // Owned from here, so every early return closes it.
    std::unique_ptr<UdpSocket> socket(new UdpSocket(std::move(impl)));
    Impl& s = *socket->impl_;
    const ENetAddress address = toEnet(bind);
    ENetAddress bound{};
    if (enet_socket_set_option(s.socket, ENET_SOCKOPT_NONBLOCK, 1) != 0 ||
        (broadcast && enet_socket_set_option(s.socket, ENET_SOCKOPT_BROADCAST, 1) != 0) ||
        enet_socket_bind(s.socket, &address) != 0 || enet_socket_get_address(s.socket, &bound) != 0) {
        return nullptr;
    }
    s.local.hostBe = bound.host;
    s.local.port = bound.port;
    return socket;
}

UdpSocket::UdpSocket(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

UdpSocket::~UdpSocket()
{
    if (impl_->socket != ENET_SOCKET_NULL) {
        enet_socket_destroy(impl_->socket);
    }
}

bool UdpSocket::sendTo(NetAddress to, std::span<const uint8_t> datagram)
{
    if (!allowed(to)) {
        return false;
    }
    const ENetAddress address = toEnet(to);
    ENetBuffer buffer{};
    // ENet's buffer is writable in its type only; sending never writes to it.
    buffer.data = const_cast<uint8_t*>(datagram.data());
    buffer.dataLength = datagram.size();
    return enet_socket_send(impl_->socket, &address, &buffer, 1) == static_cast<int>(datagram.size());
}

std::optional<std::size_t> UdpSocket::receive(std::span<uint8_t> into, NetAddress& from)
{
    ENetAddress sender{};
    ENetBuffer buffer{};
    buffer.data = impl_->scratch.data();
    buffer.dataLength = impl_->scratch.size();
    // 0: nothing waiting; < 0: an error or an interrupted call, so nothing this time either.
    const int size = enet_socket_receive(impl_->socket, &sender, &buffer, 1);
    if (size <= 0) {
        return std::nullopt;
    }
    const std::size_t kept = std::min(static_cast<std::size_t>(size), into.size());
    std::copy_n(impl_->scratch.begin(), kept, into.begin());
    from.hostBe = sender.host;
    from.port = sender.port;
    return kept;
}

NetAddress UdpSocket::local() const
{
    return impl_->local;
}

} // namespace kr::net
