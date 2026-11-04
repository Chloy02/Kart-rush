// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// PLACEHOLDER (M1 Task 1b), replaced in Task 20.
//  - Hello → Welcome with the lowest free seat, whose kart is placed at its spawn; the first join starts the clock.
//  - Each tick applies every seat's newest input and calls advance; on even ticks it first sends the eight raw
//    KartStates.
// The two byte layouts below are temporary. PredictedClient.cpp's placeholder is their other half, and Tasks 20 and 21
// replace both files together.
#include "net/server/MatchServer.hpp"

#include "core/BuildFingerprint.hpp"
#include "core/FpEnv.hpp"
#include "core/Log.hpp"
#include "core/Vec3.hpp"
#include "net/model/Wire.hpp"
#include "sim/kart/KartState.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <optional>
#include <utility>

namespace kr::net {

namespace {

// A stalled server catches up over several pumps, skipping no tick.
constexpr int kMaxTicksPerPump = 8;
constexpr int64_t kUsPerSecond = 1'000'000;

// The temporary layouts, little-endian. On Inputs: [InputUp][tick: u32][steer][throttle][buttons][charge]. On
// Snapshots: [Snapshot][tick: u32][the eight KartStates' raw bytes], the state at the start of that tick.
constexpr std::size_t kInputBytes = 1 + 4 + sizeof(sim::InputCmd);
constexpr std::size_t kSnapshotBytes = 1 + 4 + sizeof(sim::KartState) * sim::kMaxKarts;
static_assert(kSnapshotBytes <= kMaxPacketPayload);

[[nodiscard]] uint32_t readU32(std::span<const uint8_t, 4> in)
{
    return uint32_t{in[0]} | uint32_t{in[1]} << 8 | uint32_t{in[2]} << 16 | uint32_t{in[3]} << 24;
}

void writeU32(std::span<uint8_t, 4> out, uint32_t value)
{
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<uint8_t>(value >> (8 * i));
    }
}

void sendReject(Transport& transport, PeerId peer, RejectReason reason)
{
    std::array<uint8_t, kMaxPacketPayload> buffer{};
    const std::size_t size = encode(Reject{reason}, buffer);
    transport.send(peer, Channel::Reliable, std::span<const uint8_t>(buffer).first(size));
}

} // namespace

MatchServer::MatchServer(MatchConfig cfg, Transport& transport, const Clock& clock)
    : cfg_(std::move(cfg)), transport_(transport), clock_(clock), sim_(cfg_.arena, cfg_.handling, cfg_.matchSeed)
{
}

MatchServer::~MatchServer() = default;

void MatchServer::pump()
{
    const int64_t now = clock_.nowUs();
    TransportEvent event;
    while (transport_.poll(event)) {
        receive(event, now);
    }
    if (!started_) {
        return;
    }
    // Tick S is due at startUs_ + S / 60 s.
    const auto lastDue = static_cast<sim::Tick>((now - startUs_) * sim::kTickHz / kUsPerSecond);
    for (int run = 0; run < kMaxTicksPerPump && tick() <= lastDue; ++run) {
        runTick();
    }
}

sim::Tick MatchServer::tick() const
{
    return sim_.state().tick;
}

const sim::WorldState& MatchServer::state() const
{
    return sim_.state();
}

void MatchServer::receive(const TransportEvent& event, int64_t nowUs)
{
    const PeerId peer = event.packet.peer;
    switch (event.type) {
    case TransportEventType::Connected:
        break; // the client says Hello next
    case TransportEventType::Disconnected:
        // The seat stays occupied, repeating its levels (contract item 7); there is no one left to send to.
        if (Seat* seat = seatOf(peer)) {
            seat->connected = false;
        }
        break;
    case TransportEventType::Received: {
        const std::span<const uint8_t> bytes = event.packet.view();
        const std::optional<MessageType> type = peekType(bytes);
        if (type == MessageType::Hello && event.packet.channel == Channel::Reliable) {
            onHello(peer, bytes, nowUs);
        } else if (type == MessageType::InputUp && event.packet.channel == Channel::Inputs) {
            onInput(peer, bytes);
        } else {
            KR_LOG_DEBUG("match server: dropped an unexpected packet from peer %u", static_cast<unsigned>(peer));
        }
        break;
    }
    }
}

void MatchServer::onHello(PeerId peer, std::span<const uint8_t> bytes, int64_t nowUs)
{
    Hello hello;
    // A malformed Hello, or a second one from a seated client, is dropped.
    if (!decode(bytes, hello) || seatOf(peer) != nullptr) {
        return;
    }
    if (hello.protocolVersion != kProtocolVersion || hello.buildFingerprint != core::kBuildFingerprint) {
        KR_LOG_DEBUG("match server: peer %u runs another protocol or build", static_cast<unsigned>(peer));
        sendReject(transport_, peer, RejectReason::VersionMismatch);
        return;
    }
    const auto offered = seats_.begin() + std::min<std::ptrdiff_t>(cfg_.maxSeats, sim::kMaxKarts);
    const auto freeSeat = std::find_if(seats_.begin(), offered, [](const Seat& s) { return !s.occupied; });
    if (freeSeat == offered) {
        sendReject(transport_, peer, RejectReason::MatchFull);
        return;
    }
    const auto seat = static_cast<uint8_t>(freeSeat - seats_.begin());
    *freeSeat = Seat{};
    freeSeat->occupied = true;
    freeSeat->connected = true;
    freeSeat->peer = peer;

    const sim::SpawnPoint& spawn = cfg_.arena.spawns[seat];
    {
        // The position becomes sim state, so it is computed in the simulation's floating-point state, whatever the
        // caller's (ADR-002 rule 4).
        const core::ScopedSimFpState fpState;
        const core::Vec3 position = spawn.ground + core::Vec3{0.0f, sim::rideHeight(cfg_.handling), 0.0f};
        sim::placeKart(sim_.state().karts[seat], cfg_.handling, position, spawn.yawRad, 0.0f);
    }
    if (!started_) {
        started_ = true;
        startUs_ = nowUs;
    }
    KR_LOG_DEBUG("match server: peer %u took seat %u", static_cast<unsigned>(peer), static_cast<unsigned>(seat));

    Welcome welcome;
    welcome.seat = seat;
    welcome.serverTick = tick();
    welcome.matchSeed = cfg_.matchSeed;
    welcome.echoClientTimeUs = hello.clientTimeUs;
    std::array<uint8_t, kMaxPacketPayload> buffer{};
    const std::size_t size = encode(welcome, buffer);
    transport_.send(peer, Channel::Reliable, std::span<const uint8_t>(buffer).first(size));
}

void MatchServer::onInput(PeerId peer, std::span<const uint8_t> bytes)
{
    Seat* seat = seatOf(peer);
    if (seat == nullptr || bytes.size() != kInputBytes) {
        return;
    }
    const sim::Tick inputTick = readU32(bytes.subspan<1, 4>());
    // An older or repeated input changes nothing: the newest one stands.
    if (seat->hasInput && inputTick <= seat->newestTick) {
        return;
    }
    seat->newest.steer = static_cast<int8_t>(bytes[5]);
    seat->newest.throttle = static_cast<int8_t>(bytes[6]);
    seat->newest.buttons = bytes[7];
    seat->newest.charge = bytes[8];
    seat->newestTick = inputTick;
    seat->hasInput = true;
    seat->inputFresh = true;
}

void MatchServer::runTick()
{
    std::array<sim::InputCmd, sim::kMaxKarts> inputs{};
    for (std::size_t s = 0; s < seats_.size(); ++s) {
        Seat& seat = seats_[s];
        if (!seat.occupied || !seat.hasInput) {
            continue;
        }
        // An input applies whole once; after that only its levels repeat (the repeat rule), so an edge never fires
        // twice.
        inputs[s] = seat.inputFresh ? seat.newest : sim::levelsOnly(seat.newest);
        seat.inputFresh = false;
    }
    if (tick() % 2 == 0) {
        sendSnapshot();
    }
    // The placeholder step emits no events, but the buffer is per tick all the same.
    events_.clear();
    sim_.advance(inputs, events_);
}

void MatchServer::sendSnapshot()
{
    std::array<uint8_t, kSnapshotBytes> bytes{};
    bytes[0] = static_cast<uint8_t>(MessageType::Snapshot);
    writeU32(std::span(bytes).subspan<1, 4>(), tick());
    std::memcpy(bytes.data() + 5, static_cast<const void*>(state().karts.data()),
                sizeof(sim::KartState) * sim::kMaxKarts);
    for (const Seat& seat : seats_) {
        if (seat.occupied && seat.connected) {
            transport_.send(seat.peer, Channel::Snapshots, bytes);
        }
    }
}

MatchServer::Seat* MatchServer::seatOf(PeerId peer)
{
    const auto it =
        std::find_if(seats_.begin(), seats_.end(), [peer](const Seat& s) { return s.connected && s.peer == peer; });
    return it == seats_.end() ? nullptr : &*it;
}

} // namespace kr::net
