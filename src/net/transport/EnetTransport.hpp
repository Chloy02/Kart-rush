// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// ENet behind Transport (M5 D2, ADR-004's transport table). Channels: Reliable is channel 0 with
// ENET_PACKET_FLAG_RELIABLE, Inputs channel 1 unreliable and sequenced, Snapshots channel 2 with
// ENET_PACKET_FLAG_UNSEQUENCED. CRC32 checksums on. The packet throttle is held open, so ENet never drops snapshots as
// the RTT rises. Rule P11's guard (UdpSocket.hpp) applies to both factories. Used by one thread at a time; it may be
// built on one thread and handed to another before that one starts.
#pragma once

#include "net/transport/Transport.hpp"
#include "net/transport/UdpSocket.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>

namespace kr::net {

// Each a field, so that a test can lower it (D10).
struct EnetLimits {
    std::size_t peers = 10; // the server's peer slots: max players + 2, so there is room to send a Reject
    uint32_t timeoutMinMs = 5'000, timeoutMaxMs = 10'000; // a vanished peer gives Disconnected
    uint32_t packetsPerSecond = 120, burst = 60;          // per peer, listening side only (D10)
    // Reliable packets over the bucket that a peer may send before it is disconnected (review M2): the room's
    // malformedKickThreshold.
    uint32_t reliableExcessKick = 100;
    std::size_t maxPacketBytes = 4096, maxWaitingBytes = 65'536, duplicatePeers = 8;
};

class EnetTransport final : public Transport {
  public:
    // The server end: bound to `bind` (port 0: ephemeral). nullptr when it cannot be bound, or P11 refuses it.
    [[nodiscard]] static std::unique_ptr<EnetTransport> listen(NetAddress bind, const EnetLimits& limits = {});
    // A client end: connects to `server`; Connected, or Disconnected on failure or timeout, arrives through poll().
    // nullptr when P11 refuses `server`.
    [[nodiscard]] static std::unique_ptr<EnetTransport> connect(NetAddress server, const EnetLimits& limits = {});
    ~EnetTransport() override; // disconnects every peer, then destroys the host

    EnetTransport(const EnetTransport&) = delete;
    EnetTransport& operator=(const EnetTransport&) = delete;

    // Peer ids: the server is 0 to a client; clients are 1, 2, ... to the server, in connect order, never reused.
    // send() refuses more than kMaxPacketPayload, an unknown peer, or a channel above 2. poll() services the host,
    // drops a packet on an unknown channel or over kMaxPacketPayload (and counts it), and applies the token bucket: an
    // unreliable packet over it is dropped (rateLimited), but a reliable one is delivered, as ENet has acknowledged it
    // to the sender; more than reliableExcessKick of those disconnect the peer, which this end hears as Disconnected
    // (kicked).
    bool send(PeerId peer, Channel channel, std::span<const uint8_t> payload) override;
    [[nodiscard]] bool poll(TransportEvent& out) override;
    void disconnect(PeerId peer) override;
    void flush() override;

    [[nodiscard]] uint16_t localPort() const;
    [[nodiscard]] std::optional<NetAddress> peerAddress(PeerId peer) const;
    struct Stats {
        uint64_t rateLimited = 0, malformed = 0, kicked = 0;
        uint64_t datagramsSent = 0; // ENet's totalSentPackets: UDP datagrams, not our packets
    };
    [[nodiscard]] Stats stats() const;

  private:
    struct Impl; // the ENet host and peers, kept out of this header (Task 2)
    explicit EnetTransport(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace kr::net
