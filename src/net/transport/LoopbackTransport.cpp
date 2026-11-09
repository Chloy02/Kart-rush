// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// How the loopback network works. Every packet is stamped, when it is sent, with the time it becomes pollable and
// queued for its receiver; poll() hands over what is due, earliest first, and settles the sequenced channel's
// late-drop rule at that moment, as a real socket would. The delay and the loss of a packet come from the sending
// direction's own seeded stream, so a whole run is reproducible from its seeds and the clock alone.
#include "net/transport/LoopbackTransport.hpp"

#include "core/Rng.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <mutex>
#include <span>
#include <utility>
#include <vector>

namespace kr::net {

namespace {

constexpr PeerId kServerPeer = 0;

// A direction's random stream number, the second argument of core::Rng's constructor: the two directions of a link
// never share a stream, even when their conditions carry one seed.
constexpr uint64_t kUpStream = 0;
constexpr uint64_t kDownStream = 1;

// Whether a packet is lost: the draw's top bits scaled to [0, 1000) and compared with the per-mille probability. The
// scaling is a multiply-shift without Lemire's rejection step, so that a packet always takes exactly two draws, one for
// loss and one for jitter (see LinkConditions); the bias is below 1000 / 2^32 per outcome.
[[nodiscard]] bool isLost(uint32_t draw, uint16_t lossPerMille)
{
    return ((uint64_t{draw} * 1000u) >> 32u) < lossPerMille;
}

// A jitter offset in [−jitterUs, +jitterUs], by the same multiply-shift. jitterUs is clamped so that the 64-bit product
// below cannot overflow (2^31 µs is 36 minutes).
[[nodiscard]] int64_t jitterOffsetUs(uint32_t draw, uint32_t jitterUs)
{
    const uint64_t jitter = std::min<uint32_t>(jitterUs, std::numeric_limits<int32_t>::max());
    const uint64_t offsets = 2 * jitter + 1;
    return static_cast<int64_t>((uint64_t{draw} * offsets) >> 32u) - static_cast<int64_t>(jitter);
}

// One packet or connection event on its way to a receiver.
struct InFlight {
    int64_t dueUs = 0;     // when the receiver may poll it
    uint64_t sequence = 0; // network-wide send order: breaks ties in dueUs, and says which Inputs packet is newer
    TransportEventType type{};
    PeerId from = kServerPeer; // the sending peer: a client's id, or 0 for the server
    Channel channel = Channel::Reliable;
    std::vector<uint8_t> payload;
};

// The events on their way to one receiver, earliest due first and, for equal times, in send order. A packet's size is
// its payload's, so a hundred thousand queued packets cost what they carry, not 100,000 × kMaxPacketPayload.
class Queue {
  public:
    void push(InFlight entry)
    {
        heap_.push_back(std::move(entry));
        std::ranges::push_heap(heap_, later);
    }

    [[nodiscard]] bool due(int64_t nowUs) const { return !heap_.empty() && heap_.front().dueUs <= nowUs; }

    // The earliest entry, which must be due.
    InFlight pop()
    {
        std::ranges::pop_heap(heap_, later);
        InFlight entry = std::move(heap_.back());
        heap_.pop_back();
        return entry;
    }

    // Removes the entries `selected` picks, and returns how many of them were packets. `selected` is called once per
    // entry.
    template <typename Selected> uint64_t eraseIf(Selected selected)
    {
        uint64_t packets = 0;
        const auto dropped = std::ranges::remove_if(heap_, [&](const InFlight& entry) {
            if (!selected(entry)) {
                return false;
            }
            packets += entry.type == TransportEventType::Received ? 1 : 0;
            return true;
        });
        heap_.erase(dropped.begin(), dropped.end());
        std::ranges::make_heap(heap_, later);
        return packets;
    }

  private:
    // A max-heap's "less" is a min-heap's "later".
    static bool later(const InFlight& a, const InFlight& b)
    {
        return a.dueUs != b.dueUs ? a.dueUs > b.dueUs : a.sequence > b.sequence;
    }

    std::vector<InFlight> heap_;
};

// One direction of a link: its conditions and random stream, what it has carried, and the ordering state its channels
// need.
struct Way {
    Way(const LinkConditions& conditionsIn, uint64_t stream) : conditions(conditionsIn), rng(conditionsIn.seed, stream)
    {
    }

    LinkConditions conditions;
    core::Rng rng;
    LinkStats stats;
    int64_t establishedUs = 0;  // when Connected reaches the receiver: nothing reaches it sooner
    int64_t lastReliableUs = 0; // the due time of the latest Reliable-ordered event: a later one is never due sooner
    uint64_t newestInputs = 0;  // the sequence number of the newest Inputs packet the receiver has been handed
};

struct Link {
    Link(const LinkConditions& upIn, const LinkConditions& downIn) : up(upIn, kUpStream), down(downIn, kDownStream) {}

    bool open = true;
    Way up;   // client to server
    Way down; // server to client
    Queue toClient;
};

} // namespace

// Everything below is guarded by `mutex`, which is why the members are public to this file.
struct LoopbackHub::Network {
    explicit Network(const Clock& clockIn) : clock(clockIn) {}

    const Clock& clock;
    mutable std::mutex mutex;
    bool listening = false;    // listen() has made the server endpoint
    bool serverClosed = false; // ... and it has been destroyed since
    uint64_t nextSequence = 1;
    Queue toServer;          // every client's packets, merged: the server polls one queue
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

    // The queue that endpoint `self` polls.
    [[nodiscard]] Queue& inbox(PeerId self) { return self == kServerPeer ? toServer : links[self - 1].toClient; }

    // Puts a packet from `from` on its way through `way`. The loss and jitter draws are taken for every packet, lost
    // or not and Reliable or not, so a packet's fate never depends on its neighbours' channels.
    void transmit(PeerId from, Way& way, Queue& to, Channel channel, std::span<const uint8_t> payload)
    {
        ++way.stats.packetsSent;
        way.stats.payloadBytes += payload.size();
        const uint32_t lossDraw = way.rng.nextU32();
        const uint32_t jitterDraw = way.rng.nextU32();
        if (channel != Channel::Reliable && isLost(lossDraw, way.conditions.lossPerMille)) {
            ++way.stats.lost;
            return;
        }

        const int64_t delayUs = std::max<int64_t>(0, int64_t{way.conditions.latencyUs} +
                                                         jitterOffsetUs(jitterDraw, way.conditions.jitterUs));
        int64_t dueUs = std::max(clock.nowUs() + delayUs, way.establishedUs);
        if (channel == Channel::Reliable) {
            // In order: a packet the jitter would carry past the one before it waits for it, as ENet's reliable
            // channel does. Ties are settled by the send order.
            dueUs = std::max(dueUs, way.lastReliableUs);
            way.lastReliableUs = dueUs;
        }
        to.push(InFlight{dueUs, nextSequence++, TransportEventType::Received, from, channel,
                         std::vector<uint8_t>(payload.begin(), payload.end())});
    }

    // Moves the next due event for endpoint `self` into `out`, settling each packet's arrival on the way. False when
    // nothing is due.
    bool deliver(PeerId self, TransportEvent& out)
    {
        Queue& queue = inbox(self);
        const int64_t nowUs = clock.nowUs();
        while (queue.due(nowUs)) {
            InFlight entry = queue.pop();
            if (entry.type == TransportEventType::Received) {
                Link& link = links[(self == kServerPeer ? entry.from : self) - 1];
                Way& way = self == kServerPeer ? link.up : link.down;
                if (entry.channel == Channel::Inputs) {
                    // Sequenced: what arrives after a newer packet has been handed over is stale, so it is dropped.
                    if (entry.sequence < way.newestInputs) {
                        ++way.stats.lateDropped;
                        continue;
                    }
                    way.newestInputs = entry.sequence;
                }
                ++way.stats.delivered;
            }
            out = TransportEvent{}; // no stale bytes behind the payload
            out.type = entry.type;
            out.packet.peer = entry.from;
            out.packet.channel = entry.channel;
            out.packet.size = static_cast<uint16_t>(entry.payload.size()); // send() kept it within the cap
            std::ranges::copy(entry.payload, out.packet.bytes.begin());
            return true;
        }
        return false;
    }

    // Closes the open link to client `peer`. The end that closed it hears nothing more from the other, so what was
    // still on its way to it is discarded. The other end receives Disconnected one latency later, after the Reliable
    // packets sent before it (it travels in their order), and nothing after it: what would land later is discarded.
    // Both counts go to `lost`.
    void close(PeerId peer, bool byServer)
    {
        Link& link = links[peer - 1];
        link.open = false;

        Way& toCloser = byServer ? link.up : link.down;
        Queue& closerInbox = byServer ? toServer : link.toClient;
        toCloser.stats.lost +=
            closerInbox.eraseIf([&](const InFlight& entry) { return !byServer || entry.from == peer; });

        Way& toOther = byServer ? link.down : link.up;
        Queue& otherInbox = byServer ? link.toClient : toServer;
        const int64_t disconnectedUs =
            std::max(clock.nowUs() + int64_t{toOther.conditions.latencyUs}, toOther.lastReliableUs);
        toOther.lastReliableUs = disconnectedUs;
        toOther.stats.lost += otherInbox.eraseIf(
            [&](const InFlight& entry) { return (byServer || entry.from == peer) && entry.dueUs > disconnectedUs; });
        otherInbox.push(InFlight{disconnectedUs,
                                 nextSequence++,
                                 TransportEventType::Disconnected,
                                 byServer ? kServerPeer : peer,
                                 Channel::Reliable,
                                 {}});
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
        const std::scoped_lock lock(network_->mutex);
        const bool fromServer = self_ == kServerPeer;
        // A client's only peer is the server; the server's are the open clients.
        Link* link =
            fromServer ? network_->openLink(peer) : (peer == kServerPeer ? network_->openLink(self_) : nullptr);
        if (link == nullptr) {
            return false;
        }
        Way& way = fromServer ? link->down : link->up;
        if (payload.size() > kMaxPacketPayload) {
            // Refused whole, never truncated: a real transport would fragment it, and one lost fragment would lose the
            // packet. Only a send to a peer that exists is counted, on the direction it would have used.
            ++way.stats.oversizeRejected;
            return false;
        }
        network_->transmit(self_, way, fromServer ? link->toClient : network_->toServer, channel, payload);
        return true;
    }

    bool poll(TransportEvent& out) override
    {
        const std::scoped_lock lock(network_->mutex);
        return network_->deliver(self_, out);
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

LoopbackHub::LoopbackHub(const Clock& clock) : network_(std::make_shared<Network>(clock)) {}

std::unique_ptr<Transport> LoopbackHub::listen()
{
    const std::scoped_lock lock(network_->mutex);
    if (network_->listening) {
        return nullptr;
    }
    network_->listening = true;
    return std::make_unique<Endpoint>(network_, kServerPeer);
}

std::unique_ptr<Transport> LoopbackHub::connect(LinkConditions up, LinkConditions down)
{
    const std::scoped_lock lock(network_->mutex);
    Link& link = network_->links.emplace_back(up, down);
    const auto peer = static_cast<PeerId>(network_->links.size());
    // A server that has gone away answers nobody: the new link starts closed, and neither end hears of it.
    link.open = !network_->serverClosed;
    if (link.open) {
        // Each end learns of the connection after its direction's latency, and receives nothing before that.
        const int64_t nowUs = network_->clock.nowUs();
        link.up.establishedUs = link.up.lastReliableUs = nowUs + int64_t{up.latencyUs};
        link.down.establishedUs = link.down.lastReliableUs = nowUs + int64_t{down.latencyUs};
        network_->toServer.push(InFlight{link.up.establishedUs,
                                         network_->nextSequence++,
                                         TransportEventType::Connected,
                                         peer,
                                         Channel::Reliable,
                                         {}});
        link.toClient.push(InFlight{link.down.establishedUs,
                                    network_->nextSequence++,
                                    TransportEventType::Connected,
                                    kServerPeer,
                                    Channel::Reliable,
                                    {}});
    }
    return std::make_unique<Endpoint>(network_, peer);
}

LinkPairStats LoopbackHub::stats(PeerId clientPeer) const
{
    const std::scoped_lock lock(network_->mutex);
    if (clientPeer == kServerPeer || clientPeer > network_->links.size()) {
        return {};
    }
    const Link& link = network_->links[clientPeer - 1];
    return LinkPairStats{link.up.stats, link.down.stats};
}

} // namespace kr::net
