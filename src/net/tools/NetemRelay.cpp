// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// How the relay works: each pump drains both sockets, stamps every datagram with its fate from its direction's stream,
// then sends whatever has fallen due, earliest first.
#include "net/tools/NetemRelay.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace kr::net {

namespace {

// LoopbackHub's stream numbers and draw rules (LoopbackTransport.cpp), copied so that a relay and a hub link with one
// seed lose the same datagrams.
constexpr uint64_t kUpStream = 0;
constexpr uint64_t kDownStream = 1;

[[nodiscard]] bool isLost(uint32_t draw, uint16_t lossPerMille)
{
    return ((uint64_t{draw} * 1000u) >> 32u) < lossPerMille;
}

[[nodiscard]] int64_t jitterOffsetUs(uint32_t draw, uint32_t jitterUs)
{
    const uint64_t jitter = std::min<uint32_t>(jitterUs, std::numeric_limits<int32_t>::max());
    const uint64_t offsets = 2 * jitter + 1;
    return static_cast<int64_t>((uint64_t{draw} * offsets) >> 32u) - static_cast<int64_t>(jitter);
}

// The largest IPv4 UDP datagram: every datagram fits whole, so the relay never clips one.
constexpr std::size_t kMaxDatagramBytes = 65'507;

} // namespace

NetemRelay::Way::Way(const LinkConditions& conditionsIn, uint64_t stream)
    : conditions(conditionsIn), rng(conditionsIn.seed, stream)
{
}

std::unique_ptr<NetemRelay> NetemRelay::open(NetAddress server, LinkConditions up, LinkConditions down)
{
    if (!server.loopback()) {
        return nullptr;
    }
    std::unique_ptr<UdpSocket> front = UdpSocket::open(loopbackAddress(0));
    std::unique_ptr<UdpSocket> back = UdpSocket::open(loopbackAddress(0));
    if (!front || !back) {
        return nullptr;
    }
    return std::unique_ptr<NetemRelay>(new NetemRelay(std::move(front), std::move(back), server, up, down));
}

NetemRelay::NetemRelay(std::unique_ptr<UdpSocket> front, std::unique_ptr<UdpSocket> back, NetAddress server,
                       LinkConditions up, LinkConditions down)
    : front_(std::move(front)), back_(std::move(back)), server_(server), up_(up, kUpStream), down_(down, kDownStream),
      buffer_(kMaxDatagramBytes)
{
}

NetAddress NetemRelay::front() const
{
    return front_->local();
}

void NetemRelay::pump(int64_t nowUs)
{
    NetAddress from;
    while (const std::optional<std::size_t> size = front_->receive(buffer_, from)) {
        if (!client_) {
            client_ = from;
        }
        if (from == *client_) {
            take(up_, std::span(buffer_).first(*size), nowUs);
        }
    }
    while (const std::optional<std::size_t> size = back_->receive(buffer_, from)) {
        if (from == server_ && client_) {
            take(down_, std::span(buffer_).first(*size), nowUs);
        }
    }
    release(up_, *back_, server_, nowUs);
    if (client_) {
        release(down_, *front_, *client_, nowUs);
    }
}

void NetemRelay::take(Way& way, std::span<const uint8_t> datagram, int64_t nowUs)
{
    ++way.stats.datagrams;
    way.stats.bytes += datagram.size();
    const uint32_t lossDraw = way.rng.nextU32();
    const uint32_t jitterDraw = way.rng.nextU32();
    if (isLost(lossDraw, way.conditions.lossPerMille)) {
        ++way.stats.lost;
        return;
    }
    const int64_t delayUs =
        std::max<int64_t>(0, int64_t{way.conditions.latencyUs} + jitterOffsetUs(jitterDraw, way.conditions.jitterUs));
    way.held.emplace(std::pair{nowUs + delayUs, arrivals_++}, std::vector<uint8_t>(datagram.begin(), datagram.end()));
}

void NetemRelay::release(Way& way, UdpSocket& socket, NetAddress to, int64_t nowUs)
{
    while (!way.held.empty() && way.held.begin()->first.first <= nowUs) {
        if (!socket.sendTo(to, way.held.begin()->second)) {
            ++way.stats.lost; // the OS refused it (a full buffer): lost all the same
        }
        way.held.erase(way.held.begin());
    }
}

NetemRelay::DirectionStats NetemRelay::up() const
{
    return up_.stats;
}

NetemRelay::DirectionStats NetemRelay::down() const
{
    return down_.stats;
}

} // namespace kr::net
