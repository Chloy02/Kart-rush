// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// An in-process network: one server endpoint and any number of client endpoints, joined by links that never touch a
// socket. Tests, --sim-match and the bots' local matches run a whole match over it in one process.
//
// PLACEHOLDER (M1 Task 1b): lossless and instant. Every packet is delivered at once, in send order, and the link
// conditions are accepted but not applied. Task 6 replaces this file with injected latency, jitter and loss, and adds
// the link statistics. No test may depend on the placeholder's timing.
#pragma once

#include "net/Clock.hpp"
#include "net/transport/Transport.hpp"

#include <cstdint>
#include <memory>

namespace kr::net {

// One direction of a link (Task 6): a packet arrives latencyUs ± jitterUs after it was sent, and one on an unreliable
// channel is lost with probability lossPerMille / 1000. seed starts the direction's random stream.
struct LinkConditions {
    uint32_t latencyUs = 0;
    uint32_t jitterUs = 0;
    uint16_t lossPerMille = 0;
    uint64_t seed = 1;
};

// Thread-safe: one mutex per hub, so endpoints may be used from different threads, such as a server thread and the
// test that drives the clients. Endpoints share the hub's network, so they may outlive the hub.
class LoopbackHub {
  public:
    explicit LoopbackHub(const Clock& clock);

    LoopbackHub(const LoopbackHub&) = delete;
    LoopbackHub& operator=(const LoopbackHub&) = delete;

    // The server endpoint, one per hub: a second call returns nullptr. Clients may connect before it exists; their
    // Connected events and packets wait for it.
    [[nodiscard]] std::unique_ptr<Transport> listen();
    // A new client: the server sees it as peer 1, 2, … in call order, and it sees the server as peer 0. Both ends
    // receive Connected. up applies from the client to the server, down from the server to the client.
    [[nodiscard]] std::unique_ptr<Transport> connect(LinkConditions up = {}, LinkConditions down = {});

  private:
    struct Network; // the queues and the links, shared with the endpoints
    class Endpoint; // a Transport onto the network: the server's or one client's
    std::shared_ptr<Network> network_;
};

} // namespace kr::net
