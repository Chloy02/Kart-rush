// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// PLACEHOLDER (M1 Task 1b), replaced in Task 6: lossless and instant. Each endpoint has an inbox, and a send appends
// straight to the receiver's, so every packet arrives at once and in send order.
#include "net/transport/LoopbackTransport.hpp"

#include <algorithm>
#include <cstddef>
#include <deque>
#include <mutex>
#include <span>
#include <utility>
#include <vector>

namespace kr::net {

namespace {

constexpr PeerId kServerPeer = 0;

TransportEvent makeEvent(TransportEventType type, PeerId from, Channel channel = Channel::Reliable,
                         std::span<const uint8_t> payload = {})
{
    TransportEvent event;
    event.type = type;
    event.packet.peer = from;
    event.packet.channel = channel;
    event.packet.size = static_cast<uint16_t>(payload.size()); // the callers have checked it against the cap
    std::ranges::copy(payload, event.packet.bytes.begin());
    return event;
}

} // namespace

// Everything below is guarded by `mutex`.
struct LoopbackHub::Network {
    struct Link {
        bool open = true;
        std::deque<TransportEvent> clientInbox;
    };

    std::mutex mutex;
    bool listening = false;    // listen() has made the server endpoint
    bool serverClosed = false; // ... and it has been destroyed since
    std::deque<TransportEvent> serverInbox;
    std::vector<Link> links; // links[peer - 1] joins the server and client `peer`

    // The link to client `peer` while it is open, else nullptr (an unknown or disconnected peer).
    [[nodiscard]] Link* openLink(PeerId peer)
    {
        if (peer == kServerPeer || peer > links.size()) {
            return nullptr;
        }
        Link& link = links[peer - 1];
        return link.open ? &link : nullptr;
    }

    // Closes the open link to client `peer`. The end that closed it hears nothing more from the other, so its inbox
    // loses what that peer sent; the other end receives Disconnected after what was already on its way.
    void close(PeerId peer, bool byServer)
    {
        Link& link = links[peer - 1];
        link.open = false;
        if (byServer) {
            std::erase_if(serverInbox, [peer](const TransportEvent& e) { return e.packet.peer == peer; });
            link.clientInbox.push_back(makeEvent(TransportEventType::Disconnected, kServerPeer));
        } else {
            link.clientInbox.clear();
            serverInbox.push_back(makeEvent(TransportEventType::Disconnected, peer));
        }
    }
};

class LoopbackHub::Endpoint final : public Transport {
  public:
    // self: kServerPeer for the server's endpoint, else the client's own peer id.
    Endpoint(std::shared_ptr<Network> network, PeerId self) : network_(std::move(network)), self_(self) {}

    Endpoint(const Endpoint&) = delete;
    Endpoint& operator=(const Endpoint&) = delete;

    // A destroyed endpoint disconnects, so its peers are not left talking to nobody.
    ~Endpoint() override
    {
        const std::scoped_lock lock(network_->mutex);
        if (self_ == kServerPeer) {
            network_->serverClosed = true;
            for (PeerId peer = 1; peer <= network_->links.size(); ++peer) {
                if (network_->openLink(peer) != nullptr) {
                    network_->close(peer, true);
                }
            }
        } else if (network_->openLink(self_) != nullptr) {
            network_->close(self_, false);
        }
    }

    bool send(PeerId peer, Channel channel, std::span<const uint8_t> payload) override
    {
        if (payload.size() > kMaxPacketPayload) {
            return false;
        }
        const std::scoped_lock lock(network_->mutex);
        if (self_ == kServerPeer) {
            Network::Link* link = network_->openLink(peer);
            if (link == nullptr) {
                return false;
            }
            link->clientInbox.push_back(makeEvent(TransportEventType::Received, kServerPeer, channel, payload));
            return true;
        }
        if (peer != kServerPeer || network_->openLink(self_) == nullptr) {
            return false;
        }
        network_->serverInbox.push_back(makeEvent(TransportEventType::Received, self_, channel, payload));
        return true;
    }

    bool poll(TransportEvent& out) override
    {
        const std::scoped_lock lock(network_->mutex);
        std::deque<TransportEvent>& inbox =
            self_ == kServerPeer ? network_->serverInbox : network_->links[self_ - 1].clientInbox;
        if (inbox.empty()) {
            return false;
        }
        out = inbox.front();
        inbox.pop_front();
        return true;
    }

    void disconnect(PeerId peer) override
    {
        const std::scoped_lock lock(network_->mutex);
        if (self_ == kServerPeer) {
            if (network_->openLink(peer) != nullptr) {
                network_->close(peer, true);
            }
        } else if (peer == kServerPeer && network_->openLink(self_) != nullptr) {
            network_->close(self_, false);
        }
    }

  private:
    std::shared_ptr<Network> network_;
    PeerId self_;
};

// The placeholder delivers everything at once, so it never reads the clock; Task 6 schedules deliveries by it.
LoopbackHub::LoopbackHub(const Clock& /*clock*/) : network_(std::make_shared<Network>()) {}

std::unique_ptr<Transport> LoopbackHub::listen()
{
    const std::scoped_lock lock(network_->mutex);
    if (network_->listening) {
        return nullptr;
    }
    network_->listening = true;
    return std::make_unique<Endpoint>(network_, kServerPeer);
}

// The placeholder accepts the link conditions and applies none of them (Task 6 does).
std::unique_ptr<Transport> LoopbackHub::connect(LinkConditions /*up*/, LinkConditions /*down*/)
{
    const std::scoped_lock lock(network_->mutex);
    Network::Link& link = network_->links.emplace_back();
    const auto peer = static_cast<PeerId>(network_->links.size());
    // A server that has gone away answers nobody: the new link starts closed, and neither end hears of it.
    link.open = !network_->serverClosed;
    if (link.open) {
        network_->serverInbox.push_back(makeEvent(TransportEventType::Connected, peer));
        link.clientInbox.push_back(makeEvent(TransportEventType::Connected, kServerPeer));
    }
    return std::make_unique<Endpoint>(network_, peer);
}

} // namespace kr::net
