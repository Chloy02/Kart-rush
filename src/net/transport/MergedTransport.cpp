// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/transport/MergedTransport.hpp"

namespace kr::net {

MergedTransport::MergedTransport(Transport& a, Transport& b) : a_(a), b_(b) {}

bool MergedTransport::send(PeerId peer, Channel channel, std::span<const uint8_t> payload)
{
    return (peer & kMergedPeerBit) != 0 ? b_.send(peer & ~kMergedPeerBit, channel, payload)
                                        : a_.send(peer, channel, payload);
}

bool MergedTransport::poll(TransportEvent& out)
{
    if (a_.poll(out)) {
        return true;
    }
    if (b_.poll(out)) {
        out.packet.peer |= kMergedPeerBit;
        return true;
    }
    return false;
}

void MergedTransport::disconnect(PeerId peer)
{
    if ((peer & kMergedPeerBit) != 0) {
        b_.disconnect(peer & ~kMergedPeerBit);
    } else {
        a_.disconnect(peer);
    }
}

void MergedTransport::flush()
{
    a_.flush();
    b_.flush();
}

} // namespace kr::net
