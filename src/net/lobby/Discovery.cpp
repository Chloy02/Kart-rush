// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/lobby/Discovery.hpp"

#include "core/Log.hpp"
#include "net/model/ArenaIds.hpp"

#include <algorithm>
#include <limits>
#include <random>
#include <string>
#include <utility>

namespace kr::net {

namespace {

// D11's layouts, little-endian. Probe: "KRLP", u16 protocol, u32 nonce, zeros to 64 B. Reply: "KRLR", u16 protocol,
// u32 nonce, u16 game port, u8 phase, u8 humans, u8 max players, u8 arena id, u8 password flag, the 24-byte name.
constexpr std::array<uint8_t, 4> kProbeMagic = {'K', 'R', 'L', 'P'}, kReplyMagic = {'K', 'R', 'L', 'R'};
constexpr std::size_t kNonceAt = 6, kNameAt = 17;
static_assert(kNameAt + kServerNameBytes == kReplyBytes);

constexpr int64_t kSecondUs = 1'000'000;
constexpr int64_t kProbeEveryUs = kSecondUs, kForgetAfterUs = 3 * kSecondUs;
// Datagrams read per pump, so a flood cannot hold the room's thread; the rest wait for the next pump.
constexpr int kMaxDatagramsPerPump = 256;

void putU16(std::span<uint8_t> out, std::size_t at, uint16_t v)
{
    out[at] = static_cast<uint8_t>(v);
    out[at + 1] = static_cast<uint8_t>(v >> 8);
}

void putU32(std::span<uint8_t> out, std::size_t at, uint32_t v)
{
    for (std::size_t i = 0; i < 4; ++i) {
        out[at + i] = static_cast<uint8_t>(v >> (8 * i));
    }
}

uint16_t getU16(std::span<const uint8_t> in, std::size_t at)
{
    return static_cast<uint16_t>(in[at] | (in[at + 1] << 8));
}

uint32_t getU32(std::span<const uint8_t> in, std::size_t at)
{
    uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        v |= uint32_t{in[at + i]} << (8 * i);
    }
    return v;
}

bool startsWith(std::span<const uint8_t> in, const std::array<uint8_t, 4>& magic)
{
    return std::equal(magic.begin(), magic.end(), in.begin());
}

// A LAN peer's name is shown on screen: printable ASCII up to the first NUL, '?' for anything else, then NULs.
ServerName cleanName(std::span<const uint8_t> raw)
{
    ServerName name{};
    for (std::size_t i = 0; i < name.size() && raw[i] != 0; ++i) {
        name[i] = raw[i] >= 0x20 && raw[i] <= 0x7E ? static_cast<char>(raw[i]) : '?';
    }
    return name;
}

} // namespace

// ---- the responder ----

std::unique_ptr<DiscoveryResponder> DiscoveryResponder::open(NetAddress bind)
{
    std::unique_ptr<UdpSocket> socket = UdpSocket::open(bind);
    if (!socket) {
        KR_LOG_WARN("discovery: cannot bind %s; LAN discovery is off", bind.toString().c_str());
        return nullptr;
    }
    return std::unique_ptr<DiscoveryResponder>(new DiscoveryResponder(std::move(socket)));
}

DiscoveryResponder::DiscoveryResponder(std::unique_ptr<UdpSocket> socket) : socket_(std::move(socket))
{
    sentUs_.fill(std::numeric_limits<int64_t>::min()); // long ago: the whole budget is free
}

void DiscoveryResponder::pump(const DiscoveryStatus& status, int64_t nowUs)
{
    std::array<uint8_t, kProbeBytes + 1> probe{}; // one byte more, so a longer datagram shows
    NetAddress from;
    for (int i = 0; i < kMaxDatagramsPerPump; ++i) {
        const std::optional<std::size_t> size = socket_->receive(probe, from);
        if (!size) {
            return;
        }
        // Only a well-formed probe, and only while the last 32 replies are all older than a second.
        if (*size != kProbeBytes || !startsWith(probe, kProbeMagic) || sentUs_[nextSent_] > nowUs - kSecondUs) {
            ++refused_;
            continue;
        }
        std::array<uint8_t, kReplyBytes> reply{};
        std::copy(kReplyMagic.begin(), kReplyMagic.end(), reply.begin());
        putU16(reply, 4, kProtocolVersion);
        std::copy_n(probe.begin() + kNonceAt, 4, reply.begin() + kNonceAt);
        putU16(reply, 10, status.gamePort);
        reply[12] = static_cast<uint8_t>(status.phase);
        reply[13] = status.humans;
        reply[14] = status.maxPlayers;
        reply[15] = status.arenaId;
        reply[16] = status.password ? 1 : 0;
        std::copy(status.name.begin(), status.name.end(), reply.begin() + kNameAt);
        if (!socket_->sendTo(from, reply)) {
            ++refused_;
            continue;
        }
        ++replies_;
        sentUs_[nextSent_] = nowUs;
        nextSent_ = (nextSent_ + 1) % sentUs_.size();
    }
}

NetAddress DiscoveryResponder::local() const
{
    return socket_->local();
}

uint32_t DiscoveryResponder::replies() const
{
    return replies_;
}

uint32_t DiscoveryResponder::refused() const
{
    return refused_;
}

// ---- the browser ----

std::unique_ptr<DiscoveryBrowser> DiscoveryBrowser::open(NetAddress probeTo)
{
    // A loopback probe needs only a loopback socket; a broadcast one needs a broadcast socket on every interface.
    const bool broadcast = probeTo.hostBe == broadcastAddress(0).hostBe;
    std::unique_ptr<UdpSocket> socket =
        UdpSocket::open(probeTo.loopback() ? loopbackAddress(0) : anyAddress(0), broadcast);
    if (!socket) {
        return nullptr;
    }
    return std::unique_ptr<DiscoveryBrowser>(new DiscoveryBrowser(std::move(socket), probeTo));
}

DiscoveryBrowser::DiscoveryBrowser(std::unique_ptr<UdpSocket> socket, NetAddress probeTo)
    : socket_(std::move(socket)), probeTo_(probeTo)
{
}

void DiscoveryBrowser::pump(int64_t nowUs)
{
    std::erase_if(servers_, [nowUs](const auto& entry) { return nowUs - entry.second.seenUs >= kForgetAfterUs; });
    if (!lastProbeUs_ || nowUs - *lastProbeUs_ >= kProbeEveryUs) {
        lastProbeUs_ = nowUs;
        nonce_ = std::random_device{}(); // a fresh nonce per probe: a reply to an older one is refused
        std::array<uint8_t, kProbeBytes> probe{};
        std::copy(kProbeMagic.begin(), kProbeMagic.end(), probe.begin());
        putU16(probe, 4, kProtocolVersion);
        putU32(probe, kNonceAt, nonce_);
        static_cast<void>(socket_->sendTo(probeTo_, probe)); // a lost probe is retried in a second
    }
    std::array<uint8_t, kReplyBytes + 1> reply{}; // one byte more, so a longer datagram shows
    NetAddress from;
    for (int i = 0; i < kMaxDatagramsPerPump; ++i) {
        const std::optional<std::size_t> size = socket_->receive(reply, from);
        if (!size) {
            return;
        }
        onReply(std::span(reply).first(*size), from, nowUs);
    }
}

void DiscoveryBrowser::onReply(std::span<const uint8_t> d, const NetAddress& from, int64_t nowUs)
{
    // Untrusted: anyone on the LAN can answer. Exact size, magic, protocol and nonce, then every field in range.
    const auto knownArena = [](uint8_t id) {
        return std::ranges::any_of(arenaTable(), [id](const ArenaEntry& e) { return e.id == id; });
    };
    const bool valid = d.size() == kReplyBytes && startsWith(d, kReplyMagic) && getU16(d, 4) == kProtocolVersion &&
                       getU32(d, kNonceAt) == nonce_ && getU16(d, 10) != 0 &&
                       d[12] <= static_cast<uint8_t>(RoomPhase::Match) && d[13] <= sim::kMaxKarts && d[14] >= 1 &&
                       d[14] <= sim::kMaxKarts && knownArena(d[15]) && d[16] <= 1;
    const NetAddress game{from.hostBe, valid ? getU16(d, 10) : uint16_t{0}};
    if (!valid || (!servers_.contains(game) && servers_.size() >= kMaxDiscoveredServers)) {
        ++refused_;
        return;
    }
    DiscoveryStatus s;
    s.gamePort = game.port;
    s.phase = static_cast<RoomPhase>(d[12]);
    s.humans = d[13];
    s.maxPlayers = d[14];
    s.arenaId = d[15];
    s.password = d[16] == 1;
    s.name = cleanName(d.subspan(kNameAt));
    servers_[game] = DiscoveredServer{game, s, nowUs};
    ++replies_;
}

std::vector<DiscoveredServer> DiscoveryBrowser::servers(int64_t nowUs) const
{
    std::vector<DiscoveredServer> live;
    for (const auto& [address, server] : servers_) {
        if (nowUs - server.seenUs < kForgetAfterUs) {
            live.push_back(server);
        }
    }
    return live;
}

uint32_t DiscoveryBrowser::replies() const
{
    return replies_;
}

uint32_t DiscoveryBrowser::refused() const
{
    return refused_;
}

} // namespace kr::net
