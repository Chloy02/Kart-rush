// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// LAN discovery (M5 D11). The browser broadcasts a 64-byte probe (magic KRLP, the protocol, a nonce, zero padding)
// every second; a responder answers a well-formed probe of exactly 64 bytes with a 41-byte reply (magic KRLR, the
// protocol, the nonce echoed, the game port, the phase, the humans, the max players, the arena id, the password flag
// and the server's name), at most 32 replies a second. The browser forgets a server unseen for 3 s. A reply is never
// larger than its probe, so the responder cannot amplify. Tests probe 127.0.0.1 on an ephemeral port (P11). Each object
// is used by one thread at a time.
#pragma once

#include "net/model/Wire.hpp"
#include "net/transport/UdpSocket.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace kr::net {

inline constexpr uint16_t kDiscoveryPort = 47830, kGamePort = 47831;
inline constexpr std::size_t kProbeBytes = 64, kReplyBytes = 41;
static_assert(kReplyBytes <= kProbeBytes, "a reply never amplifies its probe");
inline constexpr std::size_t kMaxRepliesPerSecond = 32;  // D10: in any one second, whoever asks
inline constexpr std::size_t kMaxDiscoveredServers = 64; // the browser's list, so spoofed replies cannot grow it

// What a reply says about the room.
struct DiscoveryStatus {
    uint16_t gamePort = kGamePort;
    RoomPhase phase = RoomPhase::Lobby;
    uint8_t humans = 0, maxPlayers = 8, arenaId = 0;
    bool password = false;
    ServerName name{};
};

struct DiscoveredServer {
    NetAddress game; // the sender's IP, with the reply's gamePort
    DiscoveryStatus status;
    int64_t seenUs = 0; // the browser's clock at the newest reply
};

class DiscoveryResponder {
  public:
    // nullptr: the address is busy, or P11 refuses it. A busy port only logs, and the caller runs without discovery.
    [[nodiscard]] static std::unique_ptr<DiscoveryResponder> open(NetAddress bind);
    // Answers the probes waiting, with this status.
    void pump(const DiscoveryStatus& status, int64_t nowUs);
    [[nodiscard]] NetAddress local() const; // the bound address, with its real port (tests bind port 0)
    [[nodiscard]] uint32_t replies() const;
    [[nodiscard]] uint32_t refused() const; // malformed probes, and those over the rate limit

  private:
    explicit DiscoveryResponder(std::unique_ptr<UdpSocket> socket);
    std::unique_ptr<UdpSocket> socket_;
    std::array<int64_t, kMaxRepliesPerSecond> sentUs_; // the last replies' times, a ring: the oldest is next
    std::size_t nextSent_ = 0;
    uint32_t replies_ = 0, refused_ = 0;
};

class DiscoveryBrowser {
  public:
    // probeTo: broadcastAddress(kDiscoveryPort), or a test's 127.0.0.1 port. nullptr when P11 refuses it (any broadcast
    // in a test) or no socket can be opened.
    [[nodiscard]] static std::unique_ptr<DiscoveryBrowser> open(NetAddress probeTo);
    void pump(int64_t nowUs); // a probe every second; reads the replies
    // Seen in the last 3 s, by address.
    [[nodiscard]] std::vector<DiscoveredServer> servers(int64_t nowUs) const;
    [[nodiscard]] uint32_t replies() const; // replies kept: a new server, or a known one seen again
    [[nodiscard]] uint32_t refused() const; // anything else received: malformed, another probe's, over the cap

  private:
    DiscoveryBrowser(std::unique_ptr<UdpSocket> socket, NetAddress probeTo);
    void onReply(std::span<const uint8_t> datagram, const NetAddress& from, int64_t nowUs);
    std::unique_ptr<UdpSocket> socket_;
    NetAddress probeTo_;
    std::map<NetAddress, DiscoveredServer> servers_; // by game address
    std::optional<int64_t> lastProbeUs_;
    uint32_t nonce_ = 0; // the newest probe's: a reply must echo it
    uint32_t replies_ = 0, refused_ = 0;
};

} // namespace kr::net
