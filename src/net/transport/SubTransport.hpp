// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A Transport fed by its owner (M5 D4): poll() returns what push() queued, in order, and send(), disconnect() and
// flush() go straight to the transport beneath. The lobby layers give the match its share of one connection through
// it: the Room hands the MatchServer the match's packets, and the LobbyClient hands its PredictedClient the client's.
// Lives on its owner's thread.
#pragma once

#include "net/transport/Transport.hpp"

#include <cstdint>
#include <deque>
#include <span>

namespace kr::net {

class SubTransport final : public Transport {
  public:
    explicit SubTransport(Transport& under);

    void push(const TransportEvent& event);
    void clear(); // drops everything queued

    bool send(PeerId peer, Channel channel, std::span<const uint8_t> payload) override;
    [[nodiscard]] bool poll(TransportEvent& out) override;
    void disconnect(PeerId peer) override;
    void flush() override;

  private:
    Transport& under_;
    std::deque<TransportEvent> queue_;
};

} // namespace kr::net
