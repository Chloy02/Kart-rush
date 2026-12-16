// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// How the netcode moves packets, whatever carries them: the loopback hub in tests and tools, ENet in M5. The server
// and the client see only this interface, so the same code runs over either (spec §4, net-transport). This header is a
// contract (Task 1b); it changes only through the coordinator.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace kr::net {

// A client sees the server as peer 0; the server sees clients as 1, 2, … in connect() order.
using PeerId = uint32_t;

// ADR-004's channel map. Reliable carries the handshake (and M5's lobby); Inputs is unreliable and sequenced, a packet
// older than the newest one delivered being dropped; Snapshots is unreliable and unsequenced, so the parts of a full
// snapshot survive reordering (Task 6).
enum class Channel : uint8_t { Reliable = 0, Inputs = 1, Snapshots = 2 };

// The largest payload a packet may carry, enforced by every Transport: ENet's fragmentation threshold with checksums
// on, 1,392 B MTU − 4 B protocol header − 24 B fragment command − 4 B CRC (ADR-004). A larger payload would go out as
// fragments, and losing any one of them would lose the whole packet.
inline constexpr std::size_t kMaxPacketPayload = 1360;

// One packet as received: who sent it, on which channel, and its bytes [0, size).
struct Packet {
    PeerId peer = 0;
    Channel channel = Channel::Reliable;
    uint16_t size = 0;
    std::array<uint8_t, kMaxPacketPayload> bytes{};

    // The payload. A size beyond the array, which no Transport writes, is clamped, so a view never reads past it.
    [[nodiscard]] std::span<const uint8_t> view() const
    {
        return std::span<const uint8_t>(bytes).first(std::min<std::size_t>(size, bytes.size()));
    }
};

enum class TransportEventType : uint8_t { Connected, Disconnected, Received };

// Connected and Disconnected name the peer in packet.peer and carry no payload; Received carries one packet.
struct TransportEvent {
    TransportEventType type{};
    Packet packet;
};

// One endpoint: the server's, which talks to every client, or a client's, which talks to the server only. Each
// implementation documents which threads may call it.
class Transport {
  public:
    virtual ~Transport() = default;
    // Queues payload for peer on channel. False, sending nothing, for an unknown or disconnected peer or a payload
    // over kMaxPacketPayload: it never truncates.
    virtual bool send(PeerId peer, Channel channel, std::span<const uint8_t> payload) = 0;
    // Non-blocking: moves the next due event into out and returns true, or returns false when nothing is due.
    [[nodiscard]] virtual bool poll(TransportEvent& out) = 0;
    // Closes the link to peer: the other end receives Disconnected. Nothing for an unknown peer.
    virtual void disconnect(PeerId peer) = 0;
    // Sends what this endpoint has queued (M5 D2: ENet's packets wait for the host's next service otherwise). Every
    // pump of the server, the client and the lobby ends with it. A no-op for a transport that sends at once.
    virtual void flush() {}
};

} // namespace kr::net
