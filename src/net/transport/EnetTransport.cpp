// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// ENet behind Transport (M5 D2 and D10). Both factories call ensureEnet() (review I5); nothing here calls
// enet_initialize itself.
#include "net/transport/EnetTransport.hpp"

#include <algorithm>
#include <cstring>
#include <enet/enet.h>
#include <span>
#include <utility>
#include <vector>

namespace kr::net {

namespace {

constexpr std::size_t kChannelCount = 3; // Reliable, Inputs, Snapshots (ADR-004)

ENetAddress toEnet(const NetAddress& a)
{
    ENetAddress e{};
    e.host = a.hostBe;
    e.port = a.port;
    return e;
}

enet_uint32 flagsFor(Channel channel)
{
    switch (channel) {
    case Channel::Reliable:
        return ENET_PACKET_FLAG_RELIABLE;
    case Channel::Inputs:
        return 0; // unreliable and sequenced: ENet's default
    case Channel::Snapshots:
        return ENET_PACKET_FLAG_UNSEQUENCED;
    }
    return 0;
}

// D2's caps. CRC32 on, which kMaxPacketPayload's 1,360 B already assumes.
ENetHost* createHost(const ENetAddress* bind, std::size_t peers, const EnetLimits& limits)
{
    ENetHost* host = enet_host_create(bind, peers, kChannelCount, 0, 0);
    if (host != nullptr) {
        host->checksum = enet_crc32;
        host->maximumPacketSize = limits.maxPacketBytes;
        host->maximumWaitingData = limits.maxWaitingBytes;
        host->duplicatePeers = limits.duplicatePeers;
    }
    return host;
}

// Once Connected, on both ends. The throttle is held open (acceleration SCALE, deceleration 0), so ENet never drops an
// unreliable packet, a snapshot, as the RTT rises (ADR-004). Not while connecting: ENet sends these values to the far
// end, and a client whose values changed after its connect request fails ENet's verify-connect check (protocol.c).
void configure(ENetPeer* peer, const EnetLimits& limits)
{
    enet_peer_throttle_configure(peer, ENET_PEER_PACKET_THROTTLE_INTERVAL, ENET_PEER_PACKET_THROTTLE_SCALE, 0);
    enet_peer_timeout(peer, 0, limits.timeoutMinMs, limits.timeoutMaxMs);
}

} // namespace

struct EnetTransport::Impl {
    // One peer as this end names it. A client holds the server, as 0, from connect() on; a server adds each client at
    // its Connected. A link leaves at Disconnected, or at once when this end disconnects it (the closer hears nothing
    // more, as on the loopback), so ENet's later DISCONNECT for it finds no link and is dropped.
    struct Link {
        PeerId id = 0;
        ENetPeer* peer = nullptr;
        bool connected = false;
        double tokens = 0; // D10's bucket, listening side only
        enet_uint32 refilledMs = 0;
        uint32_t reliableExcess = 0; // reliable packets over the bucket (M2)
    };

    ENetHost* host = nullptr;
    bool listening = false;
    EnetLimits limits;
    std::vector<Link> links;
    PeerId nextId = 1; // never reused
    Stats stats;

    std::vector<Link>::iterator find(PeerId id)
    {
        return std::find_if(links.begin(), links.end(), [&](const Link& l) { return l.id == id; });
    }
    std::vector<Link>::iterator find(const ENetPeer* peer)
    {
        return std::find_if(links.begin(), links.end(), [&](const Link& l) { return l.peer == peer; });
    }

    // D10's token bucket: `burst` deep, refilled at packetsPerSecond.
    bool admit(Link& link)
    {
        const enet_uint32 now = enet_time_get();
        const enet_uint32 elapsedMs = now - link.refilledMs; // unsigned, so right across the 32-bit wrap
        const double refill = elapsedMs * (limits.packetsPerSecond / 1000.0);
        link.tokens = std::min<double>(limits.burst, link.tokens + refill);
        link.refilledMs = now;
        if (link.tokens < 1.0) {
            return false;
        }
        link.tokens -= 1.0;
        return true;
    }

    bool receive(const ENetEvent& event, TransportEvent& out)
    {
        const auto link = find(event.peer);
        if (link == links.end() || !link->connected) {
            return false;
        }
        if (listening && !admit(*link)) {
            // M2: ENet has acknowledged a reliable packet, so its sender believes it arrived: it is never dropped.
            if (event.channelID != static_cast<enet_uint8>(Channel::Reliable)) {
                ++stats.rateLimited;
                return false;
            }
            if (++link->reliableExcess > limits.reliableExcessKick) {
                ++stats.kicked;
                enet_peer_disconnect(link->peer, 0);
                out.type = TransportEventType::Disconnected;
                out.packet.peer = link->id;
                links.erase(link);
                return true;
            }
        }
        // ENet itself drops a command on a channel >= the 3 the host allows; the check stays as a guard.
        const ENetPacket& packet = *event.packet;
        if (event.channelID >= kChannelCount || packet.dataLength > kMaxPacketPayload) {
            ++stats.malformed;
            return false;
        }
        out.type = TransportEventType::Received;
        out.packet.peer = link->id;
        out.packet.channel = static_cast<Channel>(event.channelID);
        out.packet.size = static_cast<uint16_t>(packet.dataLength);
        std::memcpy(out.packet.bytes.data(), packet.data, packet.dataLength);
        return true;
    }

    // One ENet event as a TransportEvent: false when it is dropped (an unknown peer's, rate-limited or malformed).
    bool translate(const ENetEvent& event, TransportEvent& out)
    {
        out.packet.size = 0;
        switch (event.type) {
        case ENET_EVENT_TYPE_CONNECT: {
            configure(event.peer, limits);
            if (listening) {
                links.push_back({nextId++, event.peer, true, static_cast<double>(limits.burst), enet_time_get()});
                out.packet.peer = links.back().id;
            } else {
                const auto link = find(event.peer);
                if (link == links.end()) {
                    return false; // disconnected while connecting
                }
                link->connected = true;
                out.packet.peer = link->id;
            }
            out.type = TransportEventType::Connected;
            return true;
        }
        case ENET_EVENT_TYPE_DISCONNECT: {
            const auto link = find(event.peer);
            if (link == links.end()) {
                return false;
            }
            out.type = TransportEventType::Disconnected;
            out.packet.peer = link->id;
            links.erase(link);
            return true;
        }
        case ENET_EVENT_TYPE_RECEIVE: {
            const bool kept = receive(event, out);
            enet_packet_destroy(event.packet);
            return kept;
        }
        case ENET_EVENT_TYPE_NONE:
            break;
        }
        return false;
    }
};

EnetTransport::EnetTransport(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

EnetTransport::~EnetTransport()
{
    ENetHost* host = impl_->host;
    // disconnect_now: one disconnect per peer, sent at once, so the far end hears it without waiting for a timeout.
    for (ENetPeer& peer : std::span(host->peers, host->peerCount)) {
        if (peer.state != ENET_PEER_STATE_DISCONNECTED) {
            enet_peer_disconnect_now(&peer, 0);
        }
    }
    enet_host_destroy(host);
}

std::unique_ptr<EnetTransport> EnetTransport::listen(NetAddress bind, const EnetLimits& limits)
{
    ensureEnet();
    if (loopbackOnly() && !bind.loopback()) {
        return nullptr;
    }
    auto impl = std::make_unique<Impl>();
    const ENetAddress address = toEnet(bind);
    impl->host = createHost(&address, limits.peers, limits);
    if (impl->host == nullptr) {
        return nullptr;
    }
    impl->listening = true;
    impl->limits = limits;
    return std::unique_ptr<EnetTransport>(new EnetTransport(std::move(impl)));
}

std::unique_ptr<EnetTransport> EnetTransport::connect(NetAddress server, const EnetLimits& limits)
{
    ensureEnet();
    if (loopbackOnly() && !server.loopback()) {
        return nullptr;
    }
    auto impl = std::make_unique<Impl>();
    // P11: with the guard on, the client's own socket is bound to 127.0.0.1 too, not left to the system's 0.0.0.0.
    const ENetAddress local = toEnet(loopbackAddress(0));
    impl->host = createHost(loopbackOnly() ? &local : nullptr, 1, limits);
    if (impl->host == nullptr) {
        return nullptr;
    }
    impl->limits = limits;
    // Owned from here, so an early return destroys the host.
    std::unique_ptr<EnetTransport> transport(new EnetTransport(std::move(impl)));
    Impl& s = *transport->impl_;
    const ENetAddress address = toEnet(server);
    ENetPeer* peer = enet_host_connect(s.host, &address, kChannelCount, 0);
    if (peer == nullptr) {
        return nullptr;
    }
    enet_peer_timeout(peer, 0, limits.timeoutMinMs, limits.timeoutMaxMs); // a failed connect times out the same way
    s.links.push_back({0, peer});
    return transport;
}

bool EnetTransport::send(PeerId peer, Channel channel, std::span<const uint8_t> payload)
{
    const auto channelId = static_cast<std::size_t>(channel);
    const auto link = impl_->find(peer);
    if (payload.size() > kMaxPacketPayload || channelId >= kChannelCount || link == impl_->links.end() ||
        !link->connected) {
        return false;
    }
    ENetPacket* packet = enet_packet_create(payload.data(), payload.size(), flagsFor(channel));
    if (packet == nullptr) {
        return false;
    }
    if (enet_peer_send(link->peer, static_cast<enet_uint8>(channelId), packet) < 0) {
        enet_packet_destroy(packet); // not queued, so still ours
        return false;
    }
    return true;
}

bool EnetTransport::poll(TransportEvent& out)
{
    ENetEvent event{};
    // A dropped event lets the loop go on to the next, so false means nothing is due.
    while (enet_host_service(impl_->host, &event, 0) > 0) {
        if (impl_->translate(event, out)) {
            return true;
        }
    }
    return false;
}

void EnetTransport::disconnect(PeerId peer)
{
    const auto link = impl_->find(peer);
    if (link == impl_->links.end()) {
        return;
    }
    // _later: what is queued, a Reject say, is sent and acknowledged first; enet_peer_disconnect would drop it.
    enet_peer_disconnect_later(link->peer, 0);
    impl_->links.erase(link);
}

void EnetTransport::flush()
{
    enet_host_flush(impl_->host);
    // Folded into 64 bits, so ENet's 32-bit counter never wraps.
    impl_->stats.datagramsSent += impl_->host->totalSentPackets;
    impl_->host->totalSentPackets = 0;
}

uint16_t EnetTransport::localPort() const
{
    ENetAddress address{};
    if (enet_socket_get_address(impl_->host->socket, &address) != 0) {
        return 0;
    }
    return address.port;
}

std::optional<NetAddress> EnetTransport::peerAddress(PeerId peer) const
{
    const auto link = impl_->find(peer);
    if (link == impl_->links.end()) {
        return std::nullopt;
    }
    NetAddress address;
    address.hostBe = link->peer->address.host;
    address.port = link->peer->address.port;
    return address;
}

EnetTransport::Stats EnetTransport::stats() const
{
    Stats s = impl_->stats;
    s.datagramsSent += impl_->host->totalSentPackets;
    return s;
}

} // namespace kr::net
