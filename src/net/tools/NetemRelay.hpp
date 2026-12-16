// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The netem gate's impairment (M5 D16): a user-space UDP relay on 127.0.0.1, in-process, that needs no root. The client
// sends to the relay's front port; the relay forwards each datagram to the server with the up direction's fate, and the
// server's replies with the down direction's. Each direction draws exactly LoopbackHub's two numbers per datagram from
// its own seeded stream, loss then jitter, so which datagrams are lost depends only on the seed and the count. One
// thread at a time.
//
// Every datagram may be lost, whatever it carries (the relay cannot see ENet's channels), so ENet's acks and reliable
// resends meet the loss too. A held datagram goes out at the first pump at or after its due time; jitter may reorder,
// as netem does. The client is whoever sends to the front first; datagrams from anyone else, or at the back from
// anyone but the server, are dropped uncounted.
#pragma once

#include "core/Rng.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "net/transport/UdpSocket.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace kr::net {

class NetemRelay {
  public:
    // A front socket on 127.0.0.1:0 for the client, and a back socket on 127.0.0.1:0 that talks to `server`. nullptr
    // when a socket cannot be opened, or `server` is not a loopback address (the relay lives on 127.0.0.1, P11).
    [[nodiscard]] static std::unique_ptr<NetemRelay> open(NetAddress server, LinkConditions up, LinkConditions down);
    [[nodiscard]] NetAddress front() const;
    void pump(int64_t nowUs); // receive on both sides; send what is due. nowUs: any monotonic clock, in microseconds
    struct DirectionStats {
        uint64_t datagrams = 0, bytes = 0, lost = 0; // datagrams and bytes as sent, lost ones included
        [[nodiscard]] uint64_t wireBytes() const { return bytes + datagrams * 28; } // + IPv4 20 B + UDP 8 B
    };
    [[nodiscard]] DirectionStats up() const;
    [[nodiscard]] DirectionStats down() const;

  private:
    // One direction: its conditions and random stream, what it has carried, and what it holds by (due time, arrival
    // order), so equal due times keep their order.
    struct Way {
        Way(const LinkConditions& conditionsIn, uint64_t stream);
        LinkConditions conditions;
        core::Rng rng;
        DirectionStats stats;
        std::map<std::pair<int64_t, uint64_t>, std::vector<uint8_t>> held;
    };

    NetemRelay(std::unique_ptr<UdpSocket> front, std::unique_ptr<UdpSocket> back, NetAddress server, LinkConditions up,
               LinkConditions down);
    void take(Way& way, std::span<const uint8_t> datagram, int64_t nowUs);
    void release(Way& way, UdpSocket& socket, NetAddress to, int64_t nowUs);

    std::unique_ptr<UdpSocket> front_, back_;
    NetAddress server_;
    std::optional<NetAddress> client_; // learned from the first datagram at the front
    Way up_, down_;
    uint64_t arrivals_ = 0;
    std::vector<uint8_t> buffer_;
};

} // namespace kr::net
