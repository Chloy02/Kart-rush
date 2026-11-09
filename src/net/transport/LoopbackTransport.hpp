// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// An in-process network: one server endpoint and any number of client endpoints, joined by links that never touch a
// socket. Tests, --sim-match and the bots' local matches run a whole match over it in one process, with the latency,
// jitter and loss a real connection would have (ADR-005's profiles), and read what each link carried.
//
// Time is the hub's Clock, so a ManualClock makes a whole match reproducible: a packet's delay and fate come from a
// per-direction seeded random stream, never from the machine.
#pragma once

#include "net/Clock.hpp"
#include "net/transport/Transport.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>

namespace kr::net {

// What every packet costs on the wire beyond its payload, counted in the bandwidth budgets: IPv4 20 B + UDP 8 B + ENet
// about 12 B. Nominal: ENet's 4 B CRC and its acknowledgement traffic move the real figure by about 2 kbps at 60
// packets a second, which the budgets' rounding absorbs.
inline constexpr std::size_t kAssumedWireOverheadBytes = 40;

// One direction of a link (Task 6): a packet arrives latencyUs ± jitterUs after it was sent (never before it was sent),
// and one on an unreliable channel is lost with probability lossPerMille / 1000. seed starts the direction's random
// stream, so give each client's link its own: two links with one seed lose the same packets.
//
// Each packet takes exactly two numbers from the stream, one for its loss and one for its jitter, whatever its
// channel and whatever the other fields say. So which packets a direction loses depends only on the seed and on how
// many packets it has carried: changing the latency or the jitter does not move the losses.
struct LinkConditions {
    uint32_t latencyUs = 0;
    uint32_t jitterUs = 0;
    uint16_t lossPerMille = 0;
    uint64_t seed = 1;
};

// What one direction of a link has carried, cumulative.
//   packetsSent      packets send() accepted, lost ones included: they crossed the wire
//   payloadBytes     the payload bytes of those packets
//   delivered        packets poll() has handed to the receiver
//   lost             packets that never arrived: dropped by the loss roll, or discarded because the link closed
//   lateDropped      sequenced-channel (Inputs) packets that arrived after a newer one was delivered, so were dropped
//   oversizeRejected payloads over kMaxPacketPayload that send() refused; they are not in packetsSent
// The fate of a packet that has arrived is settled when the receiver polls, so delivered and lateDropped cover only
// what the receiver has polled up to now. packetsSent = delivered + lost + lateDropped + the packets still in flight.
// Connect and disconnect events are not packets and are not counted.
struct LinkStats {
    uint64_t packetsSent = 0;
    uint64_t delivered = 0;
    uint64_t lost = 0;
    uint64_t lateDropped = 0;
    uint64_t payloadBytes = 0;
    uint64_t oversizeRejected = 0;

    // What the sent packets cost on the wire: the payloads plus kAssumedWireOverheadBytes for each.
    [[nodiscard]] uint64_t wireBytes() const { return payloadBytes + packetsSent * kAssumedWireOverheadBytes; }
};

// up is the direction from the client to the server, down from the server to the client.
struct LinkPairStats {
    LinkStats up;
    LinkStats down;
};

// Thread-safe: one mutex per hub, so endpoints may be used from different threads, such as a server thread and the
// test that drives the clients. Endpoints share the hub's network, so they may outlive the hub, but not the Clock:
// every send, poll and disconnect (a destroyed endpoint disconnects) reads it.
//
// What the links model:
//   Reliable   never lost and delivered in send order: a packet that jitter would overtake waits for the one before it,
//              as ENet's reliable channel does. Retransmission delay is not modelled.
//   Inputs     unreliable and sequenced: a packet older than the newest one already delivered on it is dropped and
//              counted as lateDropped, as ENet's sequenced channels do.
//   Snapshots  unreliable and unsequenced: every packet that is not lost is delivered, in arrival order, so the two
//              halves of a full snapshot survive reordering.
//   Disconnect (either end's disconnect(), or its destroyed endpoint) reaches the other end one latency later, after
//              the Reliable packets sent before it, and nothing follows it (what would land later is discarded, counted
//              lost). The closer hears nothing more. send returns false at once on both ends, before the far end polls.
class LoopbackHub {
  public:
    explicit LoopbackHub(const Clock& clock);

    LoopbackHub(const LoopbackHub&) = delete;
    LoopbackHub& operator=(const LoopbackHub&) = delete;

    // The server endpoint, one per hub: a second call returns nullptr. Clients may connect before it exists; their
    // Connected events and packets wait for it.
    [[nodiscard]] std::unique_ptr<Transport> listen();
    // A new client: the server sees it as peer 1, 2, … in call order, and it sees the server as peer 0. Both ends
    // receive Connected, each after its direction's latencyUs (without jitter), and no packet reaches an end before
    // that. up applies from the client to the server, down from the server to the client.
    [[nodiscard]] std::unique_ptr<Transport> connect(LinkConditions up = {}, LinkConditions down = {});

    // What the link to client clientPeer has carried so far; all zeros for a peer that was never connected. Safe to
    // call while the endpoints are in use on other threads.
    [[nodiscard]] LinkPairStats stats(PeerId clientPeer) const;

  private:
    struct Network; // the queues and the links, shared with the endpoints
    class Endpoint; // a Transport onto the network: the server's or one client's
    std::shared_ptr<Network> network_;
};

} // namespace kr::net
