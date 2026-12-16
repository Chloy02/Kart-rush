// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Two server endpoints as one (M5 D3): the listen host's Room talks to remote players through ENet (a) and to the
// host's own client through an in-process loopback (b), so a render hitch on the host never times out an ENet session
// of its own. Lives on its owner's thread.
#pragma once

#include "net/transport/Transport.hpp"

#include <cstdint>
#include <span>

namespace kr::net {

// b's peer ids carry this bit; a's never reach it (ENet's ids count up from 1).
inline constexpr PeerId kMergedPeerBit = 0x8000'0000u;

class MergedTransport final : public Transport {
  public:
    // a's peer ids pass through unchanged; b's gain kMergedPeerBit. poll() drains a, then b.
    MergedTransport(Transport& a, Transport& b);

    bool send(PeerId peer, Channel channel, std::span<const uint8_t> payload) override;
    [[nodiscard]] bool poll(TransportEvent& out) override;
    void disconnect(PeerId peer) override;
    void flush() override; // flushes both

  private:
    Transport& a_;
    Transport& b_;
};

} // namespace kr::net
