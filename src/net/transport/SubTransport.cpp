// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/transport/SubTransport.hpp"

namespace kr::net {

SubTransport::SubTransport(Transport& under) : under_(under) {}

void SubTransport::push(const TransportEvent& event)
{
    queue_.push_back(event);
}

void SubTransport::clear()
{
    queue_.clear();
}

bool SubTransport::send(PeerId peer, Channel channel, std::span<const uint8_t> payload)
{
    return under_.send(peer, channel, payload);
}

bool SubTransport::poll(TransportEvent& out)
{
    if (queue_.empty()) {
        return false;
    }
    out = queue_.front();
    queue_.pop_front();
    return true;
}

void SubTransport::disconnect(PeerId peer)
{
    under_.disconnect(peer);
}

void SubTransport::flush()
{
    under_.flush();
}

} // namespace kr::net
