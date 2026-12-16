// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/lobby/Room.hpp"

#include "core/BuildFingerprint.hpp"
#include "core/FpEnv.hpp"
#include "core/Log.hpp"
#include "net/model/ArenaIds.hpp"
#include "net/model/OnlineRules.hpp"
#include "net/tools/MatchDigest.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstddef>
#include <limits>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace kr::net {

namespace {

constexpr int64_t kUsPerSecond = 1'000'000;
// M1: at most 10 LobbyStates a second, so a member toggling Ready cannot make the room send 221 B to every member each
// time; a lobby screen needs no more.
constexpr int64_t kLobbyStateIntervalUs = 100'000;

template <typename M> void sendMessage(Transport& transport, PeerId peer, const M& m)
{
    std::array<uint8_t, kMaxPacketPayload> buffer{};
    const std::size_t size = encode(m, buffer);
    transport.send(peer, Channel::Reliable, std::span<const uint8_t>(buffer).first(size));
}

// The name as the player typed it: its bytes up to the first NUL.
std::string_view typed(const PlayerName& name)
{
    return {name.data(), static_cast<std::size_t>(std::find(name.begin(), name.end(), '\0') - name.begin())};
}

SeatBrain idleBrain()
{
    return [](const sim::WorldState&, uint8_t, sim::Tick) { return sim::InputCmd{}; };
}

uint8_t bit(std::size_t seat)
{
    return static_cast<uint8_t>(1u << seat);
}

} // namespace

Room::Room(RoomConfig cfg, Transport& transport, const Clock& clock)
    : cfg_(std::move(cfg)), transport_(transport), clock_(clock), settings_(cfg_.settings)
{
    std::copy_n(cfg_.password.begin(), std::min(cfg_.password.size(), kPasswordBytes), password_.begin());
    if (cfg_.arenaRotation.empty()) {
        cfg_.arenaRotation = {0};
    }
}

Room::~Room() = default;

RoomPhase Room::phase() const
{
    return phase_;
}

bool Room::closed() const
{
    return closed_;
}

const MatchServer* Room::match() const
{
    return match_.get();
}

RoomReport Room::report() const
{
    RoomReport r = report_;
    if (match_) { // a match still running counts too: a room can be stopped mid-match
        r.ownerThreadViolations += match_->ownerThreadViolations();
    }
    return r;
}

DiscoveryStatus Room::status() const
{
    DiscoveryStatus s;
    s.gamePort = cfg_.gamePort;
    s.phase = phase_;
    s.humans = humans();
    s.maxPlayers = settings_.maxPlayers;
    s.arenaId = arenaId();
    s.password = !cfg_.password.empty();
    s.name = cfg_.serverName;
    return s;
}

uint8_t Room::humans() const
{
    return static_cast<uint8_t>(std::count_if(slots_.begin(), slots_.end(), [](const Slot& s) { return s.taken; }));
}

uint8_t Room::arenaId() const
{
    if (match_) {
        return start_.arenaId;
    }
    return cfg_.dedicated ? cfg_.arenaRotation[matchIndex_ % cfg_.arenaRotation.size()] : settings_.arenaId;
}

std::optional<std::size_t> Room::connOf(PeerId peer) const
{
    const auto it = std::find_if(conns_.begin(), conns_.end(), [peer](const Conn& c) { return c.peer == peer; });
    return it == conns_.end() ? std::nullopt : std::optional<std::size_t>(it - conns_.begin());
}

// ---- the pump ----

void Room::pump()
{
    const int64_t now = clock_.nowUs();
    TransportEvent event;
    while (transport_.poll(event)) {
        if (!closed_) {
            receive(event, now);
        }
    }
    if (!closed_) {
        dropLateJoiners(now);
        runCountdown(now);
        if (match_) {
            runMatch(now);
        }
    }
    if (dirty_ && now >= nextBroadcastUs_) {
        broadcast(now);
    }
    transport_.flush();
}

void Room::shutDown()
{
    TransportEvent event;
    while (transport_.poll(event)) { // a peer that connected since the last pump, the host's own client say
        if (event.type == TransportEventType::Connected) {
            transport_.disconnect(event.packet.peer);
        }
    }
    for (const Conn& c : conns_) {
        transport_.disconnect(c.peer);
    }
    conns_.clear();
    transport_.flush();
    closed_ = true;
}

void Room::receive(const TransportEvent& event, int64_t nowUs)
{
    const PeerId peer = event.packet.peer;
    const std::optional<std::size_t> conn = connOf(peer);
    switch (event.type) {
    case TransportEventType::Connected:
        if (!conn) {
            conns_.push_back(Conn{.peer = peer, .connectedUs = nowUs});
        }
        break;
    case TransportEventType::Disconnected:
        if (conn) {
            drop(*conn);
        }
        break;
    case TransportEventType::Received:
        // A peer the room has let go of may still have packets in flight: they are dropped.
        if (conn && conns_[*conn].slot < 0) {
            onStranger(*conn, event.packet);
        } else if (conn) {
            onMember(*conn, event);
        }
        break;
    }
}

void Room::onStranger(std::size_t conn, const Packet& packet)
{
    const std::span<const uint8_t> bytes = packet.view();
    if (peekType(bytes) == MessageType::Hello) {
        // An older client, which knows no lobby (v0.5): Reject's layout is frozen, so it can read why (I7).
        sendMessage(transport_, conns_[conn].peer, Reject{RejectReason::VersionMismatch});
        malformed(conn);
        return;
    }
    // The version first, before the size: another protocol's Join may be longer or shorter than ours (I7).
    const std::optional<JoinPrefix> prefix = peekJoinPrefix(bytes);
    if (!prefix || packet.channel != Channel::Reliable) {
        malformed(conn);
        return;
    }
    if (prefix->protocolVersion != kProtocolVersion || prefix->buildFingerprint != core::kBuildFingerprint) {
        refuse(conn, RejectReason::VersionMismatch);
        return;
    }
    Join join;
    if (!decode(bytes, join)) {
        malformed(conn);
        return;
    }
    // Constant time over all 32 bytes (D10): the time taken never shows how much of a guess was right.
    uint8_t diff = 0;
    for (std::size_t i = 0; i < kPasswordBytes; ++i) {
        diff = static_cast<uint8_t>(diff | (password_[i] ^ join.password[i]));
    }
    if (!cfg_.password.empty() && diff != 0) {
        refuse(conn, RejectReason::BadPassword);
        return;
    }
    const auto free = std::find_if(slots_.begin(), slots_.end(), [](const Slot& s) { return !s.taken; });
    if (free == slots_.end() || humans() >= settings_.maxPlayers) {
        refuse(conn, RejectReason::LobbyFull);
        return;
    }
    const auto slot = static_cast<uint8_t>(free - slots_.begin());
    Conn& c = conns_[conn];
    const bool host = !cfg_.dedicated && (c.peer & kMergedPeerBit) != 0 &&
                      std::none_of(slots_.begin(), slots_.end(), [](const Slot& s) { return s.host; });
    *free = Slot{
        .taken = true, .peer = c.peer, .name = sanitizeName(typed(join.name), slot), .look = join.look, .host = host};
    c.slot = slot;
    dirty_ = true;
    KR_LOG_INFO("room: %.16s joined, kart %u%s", free->name.data(), static_cast<unsigned>(slot + 1),
                host ? ", the host" : "");
}

void Room::onMember(std::size_t conn, const TransportEvent& event)
{
    const std::span<const uint8_t> bytes = event.packet.view();
    const std::optional<MessageType> type = peekType(bytes);
    if (type && !isLobbyMessage(*type)) {
        // The match's, judged by its own counters. With no match running, it is what was in flight at the end.
        if (matchTransport_) {
            matchTransport_->push(event);
        }
        return;
    }
    Slot& slot = slots_[static_cast<std::size_t>(conns_[conn].slot)];
    const bool reliable = event.packet.channel == Channel::Reliable;
    ReadyMsg ready;
    SettingsMsg settings;
    if (reliable && decode(bytes, ready)) {
        dirty_ = dirty_ || slot.ready != ready.ready;
        slot.ready = ready.ready;
        return;
    }
    // D7: the host's, in the Lobby phase only (a dedicated room has no host).
    if (reliable && decode(bytes, settings) && slot.host && phase_ == RoomPhase::Lobby) {
        settings_ = settings.settings;
        dirty_ = true;
        return;
    }
    // Anything else is not the protocol: an unknown type, a lobby message that does not decode or comes on another
    // channel, a second Join, a server's message, or Settings from anyone but the host or outside the Lobby phase.
    malformed(conn);
}

void Room::malformed(std::size_t conn)
{
    ++report_.malformed;
    if (++conns_[conn].malformed > cfg_.malformedKickThreshold) {
        KR_LOG_WARN("room: peer %u sent more than %u malformed packets: kicked",
                    static_cast<unsigned>(conns_[conn].peer), static_cast<unsigned>(cfg_.malformedKickThreshold));
        ++report_.kicked;
        refuse(conn, RejectReason::Kicked);
    }
}

void Room::refuse(std::size_t conn, RejectReason reason)
{
    const PeerId peer = conns_[conn].peer;
    sendMessage(transport_, peer, Reject{reason});
    transport_.flush(); // the Reject leaves before the disconnect
    transport_.disconnect(peer);
    drop(conn);
}

void Room::drop(std::size_t conn)
{
    const Conn c = conns_[conn];
    conns_.erase(conns_.begin() + static_cast<std::ptrdiff_t>(conn));
    if (c.slot < 0) {
        return;
    }
    KR_LOG_INFO("room: %.16s left", slots_[static_cast<std::size_t>(c.slot)].name.data());
    slots_[static_cast<std::size_t>(c.slot)] = Slot{};
    dirty_ = true;
    if (matchTransport_) {
        // Its seat idles from now on (M1's contract item 7); the match ignores a peer it never seated.
        TransportEvent gone;
        gone.type = TransportEventType::Disconnected;
        gone.packet.peer = c.peer;
        matchTransport_->push(gone);
    }
}

void Room::dropLateJoiners(int64_t nowUs)
{
    const int64_t deadlineUs = int64_t{cfg_.joinDeadlineSeconds} * kUsPerSecond;
    for (std::size_t i = conns_.size(); i-- > 0;) {
        if (conns_[i].slot < 0 && nowUs - conns_[i].connectedUs >= deadlineUs) {
            KR_LOG_INFO("room: peer %u sent no Join in time: disconnected", static_cast<unsigned>(conns_[i].peer));
            transport_.disconnect(conns_[i].peer);
            drop(i);
        }
    }
}

// ---- the lobby's rules (D6) ----

void Room::runCountdown(int64_t nowUs)
{
    if (phase_ == RoomPhase::Match) {
        return;
    }
    const auto ready = std::count_if(slots_.begin(), slots_.end(), [](const Slot& s) { return s.taken && s.ready; });
    if (ready > 0 && ready == humans()) {
        startMatch();
    } else if (phase_ == RoomPhase::Lobby && ready > 0) {
        const uint32_t seconds = cfg_.dedicated ? cfg_.countdownSeconds : kHostCountdownSeconds;
        phase_ = RoomPhase::Countdown;
        countdownEndUs_ = nowUs + int64_t{seconds} * kUsPerSecond;
        nextCountdownSendUs_ = nowUs + kUsPerSecond;
        dirty_ = true;
    } else if (phase_ == RoomPhase::Countdown && ready == 0) {
        phase_ = RoomPhase::Lobby;
        dirty_ = true;
    } else if (phase_ == RoomPhase::Countdown && nowUs >= countdownEndUs_) {
        startMatch();
    } else if (phase_ == RoomPhase::Countdown && nowUs >= nextCountdownSendUs_) {
        nextCountdownSendUs_ += kUsPerSecond; // once a second, so a lobby screen can show it run down
        dirty_ = true;
    }
}

SeatBrain Room::brainFor(uint8_t seat, uint8_t botMask, const sim::ArenaDef& arena) const
{
    if (!settings_.bots || !cfg_.bots) {
        return idleBrain();
    }
    return cfg_.bots({.arena = &arena,
                      .handling = cfg_.handling,
                      .rules = onlineRules(start_),
                      .matchSeed = start_.matchSeed,
                      .seat = seat,
                      .botMask = botMask,
                      .level = settings_.botLevel});
}

void Room::startMatch()
{
    start_ = StartMatch{};
    start_.arenaId = arenaId();
    start_.combat = true;
    start_.matchTicks = uint32_t{settings_.matchSeconds} * sim::kTickHz;
    start_.matchSeed = cfg_.firstSeed + matchIndex_;
    ++matchIndex_;

    // I1: the rules come from onlineRules, as every client's do.
    MatchConfig mc;
    mc.arena = arenaForId(start_.arenaId).value();
    mc.handling = cfg_.handling;
    mc.matchSeed = start_.matchSeed;
    mc.rules = onlineRules(start_);
    mc.arenaId = start_.arenaId;
    uint8_t members = 0;
    for (std::size_t seat = 0; seat < slots_.size(); ++seat) {
        members = static_cast<uint8_t>(members | (slots_[seat].taken ? bit(seat) : 0));
    }
    botSeats_ = settings_.bots ? static_cast<uint8_t>(~members) : uint8_t{0};
    mc.expectedSeats = static_cast<uint8_t>(std::popcount(static_cast<unsigned>(members | botSeats_)));

    // Built here, on the room's thread, which its physics world belongs to (ADR-002).
    matchTransport_ = std::make_unique<SubTransport>(transport_);
    match_ = std::make_unique<MatchServer>(mc, *matchTransport_, clock_);
    events_.clear();
    match_->setTickObserver([this](const ServerTickRecord&, std::span<const sim::SimEvent> events) {
        events_.insert(events_.end(), events.begin(), events.end());
    });
    matchPeers_ = {};
    // I1: the bots' brains first (a graph build can take a while), then the StartMatch messages, sent now, and only
    // then the Hello deadline, so that neither eats the members' time.
    for (std::size_t seat = 0; seat < slots_.size(); ++seat) {
        if ((botSeats_ & bit(seat)) != 0) {
            match_->setSeatBrain(static_cast<uint8_t>(seat), brainFor(static_cast<uint8_t>(seat), botSeats_, mc.arena));
        }
    }
    for (std::size_t seat = 0; seat < slots_.size(); ++seat) {
        if (slots_[seat].taken) {
            const auto s = static_cast<uint8_t>(seat);
            match_->reserveSeat(s, slots_[seat].peer);
            matchPeers_[seat] = slots_[seat].peer;
            StartMatch mine = start_;
            mine.seat = s;
            sendMessage(transport_, slots_[seat].peer, mine);
        }
    }
    transport_.flush();
    phase_ = RoomPhase::Match;
    helloDeadlineUs_ = clock_.nowUs() + int64_t{cfg_.helloDeadlineSeconds} * kUsPerSecond;
    endUs_.reset();
    dirty_ = true;
    report_.humans = static_cast<uint8_t>(std::popcount(static_cast<unsigned>(members)));
    report_.bots = static_cast<uint8_t>(std::popcount(static_cast<unsigned>(botSeats_)));
    KR_LOG_INFO("room: match %u starts: %u humans, %u bots", static_cast<unsigned>(matchIndex_),
                static_cast<unsigned>(report_.humans), static_cast<unsigned>(report_.bots));
}

void Room::runMatch(int64_t nowUs)
{
    if (!match_->started() && nowUs >= helloDeadlineUs_) {
        // D6: a member that has not said Hello by now loses its seat to a bot, so the match always starts.
        uint8_t seated = 0;
        for (const ClientLinkStats& link : match_->linkStats()) {
            seated = static_cast<uint8_t>(seated | bit(link.seat));
        }
        const sim::ArenaDef arena = arenaForId(start_.arenaId).value();
        for (std::size_t seat = 0; seat < matchPeers_.size(); ++seat) {
            if (matchPeers_[seat] && (seated & bit(seat)) == 0) {
                botSeats_ = static_cast<uint8_t>(botSeats_ | bit(seat));
                match_->setSeatBrain(static_cast<uint8_t>(seat),
                                     brainFor(static_cast<uint8_t>(seat), botSeats_, arena));
                --report_.humans;
                ++report_.bots;
                dirty_ = true;
            }
        }
    }
    match_->pump();
    if (!endUs_ && match_->tick() >= start_.matchTicks) {
        endUs_ = nowUs;
    }
    // M7 (M5 review M10): a dedicated server whose match has no human left in it (each has gone, or sat it out for a
    // bot) ends it now, so the newcomers waiting in the lobby need not wait out the bots. A listen host's host plays.
    bool humanLeft = false;
    for (std::size_t seat = 0; seat < matchPeers_.size(); ++seat) {
        humanLeft = humanLeft || (matchPeers_[seat] && (botSeats_ & bit(seat)) == 0 && connOf(*matchPeers_[seat]));
    }
    if ((cfg_.dedicated && !humanLeft) || (endUs_ && nowUs - *endUs_ >= int64_t{cfg_.resultsSeconds} * kUsPerSecond)) {
        finishMatch();
    }
}

void Room::finishMatch()
{
    ++report_.matches;
    report_.eventsDigest = eventsDigest(events_);
    report_.standingsDigest = standingsDigest(match_->state().match);
    report_.ownerThreadViolations += match_->ownerThreadViolations();
    KR_LOG_INFO("room: match %u is over", static_cast<unsigned>(report_.matches));
    for (const std::optional<PeerId>& peer : matchPeers_) {
        if (peer && connOf(*peer)) {
            sendMessage(transport_, *peer, ReturnToLobbyMsg{});
        }
    }
    match_.reset();
    matchTransport_.reset();
    matchPeers_ = {};
    botSeats_ = 0;
    for (Slot& s : slots_) {
        s.ready = false;
    }
    phase_ = RoomPhase::Lobby;
    dirty_ = true;
    closed_ = cfg_.once;
}

void Room::broadcast(int64_t nowUs)
{
    dirty_ = false;
    nextBroadcastUs_ = nowUs + kLobbyStateIntervalUs;
    LobbyState state;
    state.phase = phase_;
    if (phase_ == RoomPhase::Countdown) {
        const int64_t leftUs = std::max<int64_t>(countdownEndUs_ - nowUs, 0);
        state.countdownTicks = static_cast<uint16_t>(std::min<int64_t>(
            (leftUs * sim::kTickHz + kUsPerSecond - 1) / kUsPerSecond, std::numeric_limits<uint16_t>::max()));
    }
    state.settings = settings_;
    state.settings.arenaId = arenaId();
    state.dedicated = cfg_.dedicated;
    state.password = !cfg_.password.empty();
    state.serverName = cfg_.serverName;
    for (std::size_t seat = 0; seat < slots_.size(); ++seat) {
        const Slot& s = slots_[seat];
        LobbySlot& out = state.slots[seat];
        if (s.taken) {
            out = LobbySlot{
                .kind = LobbySlot::Kind::Human, .ready = s.ready, .host = s.host, .name = s.name, .look = s.look};
        } else if ((botSeats_ & bit(seat)) != 0) {
            out.kind = LobbySlot::Kind::Bot;
        }
    }
    for (std::size_t seat = 0; seat < slots_.size(); ++seat) {
        if (slots_[seat].taken) {
            state.you = static_cast<uint8_t>(seat);
            sendMessage(transport_, slots_[seat].peer, state);
        }
    }
}

// ---- RoomThread ----

namespace {

// As MatchServerThread's: 1 ms keeps each tick within about a millisecond of its due time.
constexpr std::chrono::milliseconds kPumpInterval{1};

} // namespace

RoomThread::RoomThread(RoomConfig cfg, Transport& transport, const Clock& clock, std::optional<NetAddress> discovery)
    : cfg_(std::move(cfg)), transport_(transport), clock_(clock), discovery_(discovery)
{
}

RoomThread::~RoomThread()
{
    stop();
}

void RoomThread::start()
{
    if (started_) {
        return;
    }
    started_ = true;
    thread_ = std::thread([this] { run(); });
}

void RoomThread::stop()
{
    if (!thread_.joinable()) {
        return;
    }
    stopRequested_.store(true, std::memory_order_release);
    thread_.join();
}

bool RoomThread::closed() const
{
    return closed_.load(std::memory_order_acquire);
}

RoomReport RoomThread::report() const
{
    return report_;
}

void RoomThread::run()
{
    // A new thread does not reliably start in the simulation's floating-point state (ADR-002 rule 4).
    const core::ScopedSimFpState fpState;
    // On the heap, and on this thread: each match's server is large, and its physics world belongs to this thread.
    std::unique_ptr<Room> room;
    bool failed = false;
    try {
        room = std::make_unique<Room>(cfg_, transport_, clock_);
        // Every graph a match here can need is built now, before the lobby opens, so that no match start waits for one.
        if (cfg_.settings.bots && cfg_.bots) {
            // A dedicated server's whole rotation (the Room's {0} when it is empty), or a host's arena.
            std::vector<uint8_t> arenas = !cfg_.dedicated              ? std::vector<uint8_t>{cfg_.settings.arenaId}
                                          : cfg_.arenaRotation.empty() ? std::vector<uint8_t>{0}
                                                                       : cfg_.arenaRotation;
            std::ranges::sort(arenas);
            arenas.erase(std::unique(arenas.begin(), arenas.end()), arenas.end());
            for (const uint8_t id : arenas) {
                const sim::ArenaDef arena = arenaForId(id).value();
                static_cast<void>(cfg_.bots({.arena = &arena,
                                             .handling = cfg_.handling,
                                             .matchSeed = cfg_.firstSeed,
                                             .botMask = 0xFF,
                                             .level = cfg_.settings.botLevel}));
            }
        }
        std::unique_ptr<DiscoveryResponder> responder;
        if (discovery_) {
            responder = DiscoveryResponder::open(*discovery_);
            if (!responder) {
                KR_LOG_WARN("room: discovery cannot use %s: running without it", discovery_->toString().c_str());
            }
        }
        while (!stopRequested_.load(std::memory_order_acquire)) {
            room->pump();
            if (responder) {
                responder->pump(room->status(), clock_.nowUs());
            }
            closed_.store(room->closed(), std::memory_order_release);
            std::this_thread::sleep_for(kPumpInterval);
        }
    } catch (const std::exception& e) {
        KR_LOG_ERROR("room: stopped by an error: %s", e.what());
        failed = true;
        closed_.store(true, std::memory_order_release); // before any peer hears the room is gone
        if (room) {
            room->shutDown();
        }
    }
    if (room) {
        report_ = room->report(); // read by the owner after join()
    }
    report_.failed = failed;
}

// ---- HostedRoom ----

namespace {

// ENet's peer slots: every remote seat (the host plays over the loopback) and two more, so that a joiner beyond them
// still connects and hears LobbyFull (D2). The host may raise maxPlayers in the lobby, so this is 8's figure.
EnetLimits hostLimits(EnetLimits limits)
{
    limits.peers = std::size_t{sim::kMaxKarts} + 2;
    return limits;
}

} // namespace

HostedRoom::HostedRoom(HostConfig cfg)
    : enet_(EnetTransport::listen(cfg.bind, hostLimits(cfg.limits))), hubServer_(hub_.listen()),
      hostEnd_(hub_.connect())
{
    if (!enet_) {
        throw std::runtime_error("cannot host on " + cfg.bind.toString());
    }
    merged_ = std::make_unique<MergedTransport>(*enet_, *hubServer_);
    discovery_ = cfg.discovery;
    if (discovery_ && cfg.bind.loopback() && !discovery_->loopback()) {
        discovery_ = loopbackAddress(0); // B3
    }
    cfg.room.dedicated = false;
    port_ = enet_->localPort();
    cfg.room.gamePort = port_;
    thread_ = std::make_unique<RoomThread>(std::move(cfg.room), *merged_, clock_, discovery_);
    thread_->start();
}

HostedRoom::~HostedRoom()
{
    stop();
}

Transport& HostedRoom::hostClientTransport()
{
    return *hostEnd_;
}

const Clock& HostedRoom::clock() const
{
    return clock_;
}

uint16_t HostedRoom::port() const
{
    return port_; // never enet_'s: the room thread owns it (M9)
}

std::optional<NetAddress> HostedRoom::discoveryAddress() const
{
    return discovery_;
}

void HostedRoom::stop()
{
    thread_->stop();
}

RoomReport HostedRoom::report() const
{
    return thread_->report();
}

} // namespace kr::net
