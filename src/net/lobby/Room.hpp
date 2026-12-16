// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The server side of the lobby (M5 D4, D6, D7, D9, D10; ADR-005's room without a host). A Room owns the listening
// transport: lobby messages (isLobbyMessage) are its own, and everything else goes to the match through a SubTransport.
// A lobby slot is the match seat: at StartMatch the room reserves each member's seat (MatchServer::reserveSeat) and
// gives the empty ones to bots, and each member then says Hello as in M1. After the results it returns everyone to the
// lobby.
//
// The room's rules (D6): a countdown starts when the first human readies (countdownSeconds on a dedicated server,
// kHostCountdownSeconds for a listen host), stops when nobody is ready, and the match starts at its end or at once when
// every human is ready. Bots, when on, fill every empty seat up to 8. A member that has not said Hello
// helloDeadlineSeconds after StartMatch has gone out (the bots' brains are built before it: review I1) has its seat
// taken by a bot (an idle one with bots off), so the match always starts; its late Hello gets Reject{MatchFull}, and it
// sits that match out in the lobby. ReturnToLobby comes resultsSeconds after the match's end. LobbyState goes out at
// most every 100 ms, the newest state, so no member's messages make the room send more (review M1). A newcomer during a
// match waits in the lobby, and a leaver's seat idles (M1's contract item 7), but a dedicated server ends a match with
// no human left in it at once, results and all (M7). A dedicated server rotates arenaRotation, one per match; seeds are
// firstSeed, firstSeed + 1, ... per match.
//
// The trust boundary (D10): a peer that has not joined within joinDeadlineSeconds is disconnected; one that sends more
// than malformedKickThreshold malformed packets gets Reject{Kicked} and is disconnected. Join is checked for its
// version (peekJoinPrefix, before its size: I7), then decoded, then its password (constant time), then for a free
// seat; each refusal is a Reject and a disconnect. Names are sanitised (D9). Only a listen host's host sends Settings,
// in the Lobby phase only; every other lobby message out of place is counted as malformed. Passwords are never logged.
//
// RoomThread runs a Room on its own thread; HostedRoom is the listen host's whole server (D3, D21), so the game starts
// no thread itself (P3).
#pragma once

#include "net/Clock.hpp"
#include "net/lobby/Discovery.hpp"
#include "net/model/Wire.hpp"
#include "net/server/MatchServer.hpp"
#include "net/transport/EnetTransport.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "net/transport/MergedTransport.hpp"
#include "net/transport/SubTransport.hpp"
#include "net/transport/Transport.hpp"
#include "net/transport/UdpSocket.hpp"
#include "sim/Events.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/tools/BotHook.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace kr::net {

// D6: a listen host's countdown, whatever RoomConfig::countdownSeconds says (that one is the dedicated server's).
inline constexpr uint32_t kHostCountdownSeconds = 3;

struct RoomConfig {
    bool dedicated = true; // false: the in-game host; its first loopback joiner (kMergedPeerBit) is the host
    ServerName serverName{'K', 'a', 'r', 't', ' ', 'R', 'u', 's', 'h'};
    std::string password;                  // empty: none; at most kPasswordBytes (the rest is ignored)
    LobbySettings settings{};              // dedicated: fixed; host: the starting values
    std::vector<uint8_t> arenaRotation{0}; // dedicated: one per match, in turn; ids in ArenaIds
    uint32_t countdownSeconds = 10, resultsSeconds = 13, joinDeadlineSeconds = 5, helloDeadlineSeconds = 5;
    uint32_t malformedKickThreshold = 100;
    uint64_t firstSeed = 1;
    bool once = false; // close after the first match's ReturnToLobby
    sim::HandlingDef handling{};
    sim::BotFactory bots;          // required when settings.bots (P10: passed in, never made here)
    uint16_t gamePort = kGamePort; // what discovery replies carry: the bound port (HostedRoom sets it)
};

struct RoomReport {
    uint32_t matches = 0, kicked = 0, malformed = 0;
    uint8_t humans = 0, bots = 0;                   // in the last match
    uint64_t eventsDigest = 0, standingsDigest = 0; // the last finished match's (net/tools/MatchDigest.hpp)
    uint64_t ownerThreadViolations = 0; // summed over its matches' MatchServers: 0 in a correct program (P3)
    bool failed = false;                // RoomThread: an exception stopped the room (review M8)
};

// One thread: the one that constructs it, as MatchServer, which it builds for each match on that thread.
class Room {
  public:
    Room(RoomConfig cfg, Transport& transport, const Clock& clock);
    ~Room();

    Room(const Room&) = delete;
    Room& operator=(const Room&) = delete;

    void pump(); // the lobby, then the match's pump; flushes
    [[nodiscard]] RoomPhase phase() const;
    [[nodiscard]] bool closed() const;
    [[nodiscard]] DiscoveryStatus status() const;
    [[nodiscard]] const MatchServer* match() const; // tests, in virtual time; nullptr outside a match
    [[nodiscard]] RoomReport report() const;
    // Lets every peer go, those the room has not polled yet too, so each hears Disconnected; closed() from then on.
    void shutDown();

  private:
    struct Conn { // a connected peer: a member once it has joined
        PeerId peer = 0;
        int64_t connectedUs = 0;
        uint32_t malformed = 0;
        int slot = -1; // -1: not joined yet
    };
    struct Slot {
        bool taken = false;
        PeerId peer = 0;
        PlayerName name{};
        KartLookBytes look{}; // from its Join, as sent (M6 D17)
        bool ready = false, host = false;
    };

    void receive(const TransportEvent& event, int64_t nowUs);
    void onStranger(std::size_t conn, const Packet& packet);
    void onMember(std::size_t conn, const TransportEvent& event);
    void malformed(std::size_t conn);
    void refuse(std::size_t conn, RejectReason reason); // Reject, then disconnect
    void drop(std::size_t conn);                        // forget it, and leave its slot
    void dropLateJoiners(int64_t nowUs);
    void runCountdown(int64_t nowUs);
    void startMatch();
    void runMatch(int64_t nowUs);
    void finishMatch();
    void broadcast(int64_t nowUs);
    [[nodiscard]] SeatBrain brainFor(uint8_t seat, uint8_t botMask, const sim::ArenaDef& arena) const;
    [[nodiscard]] std::optional<std::size_t> connOf(PeerId peer) const;
    [[nodiscard]] uint8_t humans() const;
    [[nodiscard]] uint8_t arenaId() const; // the running match's, or the next one's

    RoomConfig cfg_;
    Transport& transport_;
    const Clock& clock_;
    LobbySettings settings_;
    std::array<char, kPasswordBytes> password_{};
    std::vector<Conn> conns_;
    std::array<Slot, sim::kMaxKarts> slots_{};
    RoomPhase phase_ = RoomPhase::Lobby;
    int64_t countdownEndUs_ = 0, nextCountdownSendUs_ = 0;
    bool dirty_ = false;          // the lobby changed: everyone gets a LobbyState at the end of a pump, from
    int64_t nextBroadcastUs_ = 0; // this time on (M1)
    bool closed_ = false;
    uint32_t matchIndex_ = 0;
    RoomReport report_;

    // The match, while there is one.
    std::unique_ptr<SubTransport> matchTransport_;
    std::unique_ptr<MatchServer> match_;
    StartMatch start_;
    std::array<std::optional<PeerId>, sim::kMaxKarts> matchPeers_{}; // the members it started with, by seat
    uint8_t botSeats_ = 0;
    int64_t helloDeadlineUs_ = 0;
    std::optional<int64_t> endUs_; // when the match's last tick ran
    std::vector<sim::SimEvent> events_;
};

// A Room on its own thread, pumped about every millisecond, with an optional discovery responder pumped there too
// (MatchServerThread's pattern). start() warms sharedNavGraph through `bots` on that thread, before the lobby opens,
// for every arena a dedicated server rotates, or a host's arena (review I1). An exception on the room thread (a mesh
// NavGraph refuses, a bot factory's invalid_argument, bad_alloc) is logged and stops the room: Room::shutDown lets
// every peer go, closed() turns true and the report says failed (review M8). The transport and the clock must outlive
// it and be safe to use from the room thread.
class RoomThread {
  public:
    RoomThread(RoomConfig cfg, Transport& transport, const Clock& clock, std::optional<NetAddress> discovery = {});
    ~RoomThread(); // stop()

    RoomThread(const RoomThread&) = delete;
    RoomThread& operator=(const RoomThread&) = delete;

    void start();                            // once only
    void stop();                             // idempotent; the Room and its match are destroyed on the room thread
    [[nodiscard]] bool closed() const;       // any thread: closed after the first match with once, or failed
    [[nodiscard]] RoomReport report() const; // after stop()

  private:
    void run();

    RoomConfig cfg_;
    Transport& transport_;
    const Clock& clock_;
    std::optional<NetAddress> discovery_;
    std::thread thread_;
    bool started_ = false;
    std::atomic<bool> stopRequested_{false}, closed_{false};
    RoomReport report_; // written by the room thread as it ends, read after join()
};

// The listen host (D3, D21): an EnetTransport on `bind`, a LoopbackHub for the host's own client, a MergedTransport, a
// SteadyClock and a RoomThread with discovery. The room is always a listen host's (dedicated = false), its gamePort the
// bound one. B3: when `bind` is loopback, a discovery address that is not loopback becomes 127.0.0.1:0 (never UDP 47830
// on all interfaces).
struct HostConfig {
    RoomConfig room;
    NetAddress bind;
    std::optional<NetAddress> discovery;
    EnetLimits limits{}; // its peers is set by HostedRoom: 8 + 2
};

// The game's thread uses hostClientTransport() and clock(); everything else runs on the room thread. Whatever is built
// on hostClientTransport() (the host's LobbyClient and PredictedClient) must be destroyed before the HostedRoom.
class HostedRoom {
  public:
    explicit HostedRoom(HostConfig cfg); // starts the thread; throws std::runtime_error when `bind` cannot be bound
    ~HostedRoom();

    HostedRoom(const HostedRoom&) = delete;
    HostedRoom& operator=(const HostedRoom&) = delete;

    [[nodiscard]] Transport& hostClientTransport(); // the host's LobbyClient connects through this
    [[nodiscard]] const Clock& clock() const;
    [[nodiscard]] uint16_t port() const; // the bound port, read once at construction (review M9)
    // Where the discovery responder is asked to bind, after B3's rule; nullopt for none.
    [[nodiscard]] std::optional<NetAddress> discoveryAddress() const;
    void stop();
    [[nodiscard]] RoomReport report() const; // after stop()

  private:
    SteadyClock clock_;
    LoopbackHub hub_{clock_};
    std::unique_ptr<EnetTransport> enet_;
    std::unique_ptr<Transport> hubServer_, hostEnd_;
    std::unique_ptr<MergedTransport> merged_;
    std::optional<NetAddress> discovery_;
    uint16_t port_ = 0;
    std::unique_ptr<RoomThread> thread_;
};

} // namespace kr::net
