// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// PLACEHOLDER (M1 Task 1b), replaced in Task 21.
//  - Hello once, on Connected; Welcome gives the seat.
//  - Each snapshot's karts are copied into predicted(). The first snapshot starts a tick clock at its tick, and from
//    then on the client sends one tick-tagged input per tick.
// The byte layouts are MatchServer.cpp's temporary ones, and Tasks 20 and 21 replace both files together.
#include "net/client/PredictedClient.hpp"

#include "core/BuildFingerprint.hpp"
#include "core/Log.hpp"
#include "net/model/Wire.hpp"
#include "sim/kart/KartState.hpp"

#include <array>
#include <cstddef>
#include <cstring>
#include <optional>
#include <utility>

namespace kr::net {

namespace {

constexpr PeerId kServerPeer = 0;
constexpr int64_t kUsPerSecond = 1'000'000;

// MatchServer.cpp's temporary layouts, little-endian. On Inputs: [InputUp][tick: u32][steer][throttle][buttons]
// [charge]. On Snapshots: [Snapshot][tick: u32][the eight KartStates' raw bytes].
constexpr std::size_t kInputBytes = 1 + 4 + sizeof(sim::InputCmd);
constexpr std::size_t kSnapshotBytes = 1 + 4 + sizeof(sim::KartState) * sim::kMaxKarts;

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

[[nodiscard]] const char* describe(RejectReason reason)
{
    return reason == RejectReason::MatchFull ? "the match is full" : "it runs another protocol version or build";
}

} // namespace

// The placeholder simulates nothing, so it needs neither the arena nor the handling.
PredictedClient::PredictedClient(ClientConfig /*cfg*/, Transport& transport, const Clock& clock, LocalInputSource input)
    : transport_(transport), clock_(clock), input_(std::move(input)), predicted_(sim::emptyWorld(0))
{
}

PredictedClient::~PredictedClient() = default;

void PredictedClient::pump()
{
    const int64_t now = clock_.nowUs();
    TransportEvent event;
    while (transport_.poll(event)) {
        receive(event, now);
    }
    sendDueInputs(now);
}

bool PredictedClient::joined() const
{
    return joined_;
}

uint8_t PredictedClient::seat() const
{
    return seat_;
}

const sim::WorldState& PredictedClient::predicted() const
{
    return predicted_;
}

void PredictedClient::receive(const TransportEvent& event, int64_t nowUs)
{
    switch (event.type) {
    case TransportEventType::Connected:
        // An endpoint connects once, so this is the one Hello (contract item 1).
        connected_ = true;
        sendHello(nowUs);
        break;
    case TransportEventType::Disconnected:
        connected_ = false;
        KR_LOG_INFO("client: disconnected from the server");
        break;
    case TransportEventType::Received: {
        const std::span<const uint8_t> bytes = event.packet.view();
        const std::optional<MessageType> type = peekType(bytes);
        const Channel channel = event.packet.channel;
        if (type == MessageType::Welcome && channel == Channel::Reliable) {
            Welcome welcome;
            if (!joined_ && decode(bytes, welcome)) {
                joined_ = true;
                seat_ = welcome.seat;
                predicted_ = sim::emptyWorld(welcome.matchSeed);
            }
        } else if (type == MessageType::Reject && channel == Channel::Reliable) {
            Reject reject;
            if (decode(bytes, reject)) {
                KR_LOG_WARN("client: the server refused to seat this client: %s", describe(reject.reason));
            }
        } else if (type == MessageType::Snapshot && channel == Channel::Snapshots) {
            onSnapshot(bytes, nowUs);
        }
        break;
    }
    }
}

void PredictedClient::onSnapshot(std::span<const uint8_t> bytes, int64_t nowUs)
{
    if (!joined_ || bytes.size() != kSnapshotBytes) {
        return;
    }
    const sim::Tick snapshotTick = readU32(bytes.subspan<1, 4>());
    // Snapshots is an unsequenced channel: one older than the newest applied is stale.
    if (synced_ && snapshotTick <= snapshotTick_) {
        return;
    }
    std::memcpy(static_cast<void*>(predicted_.karts.data()), bytes.data() + 5, sizeof(sim::KartState) * sim::kMaxKarts);
    predicted_.tick = snapshotTick;
    snapshotTick_ = snapshotTick;
    if (!synced_) {
        synced_ = true;
        syncUs_ = nowUs;
        syncTick_ = snapshotTick;
        // The server has applied an input for the snapshot's tick already.
        nextInputTick_ = snapshotTick + 1;
    }
}

void PredictedClient::sendHello(int64_t nowUs)
{
    Hello hello;
    hello.buildFingerprint = core::kBuildFingerprint;
    // Truncated to 32 bits, so it wraps every 71 minutes; only differences of it are ever used.
    hello.clientTimeUs = static_cast<uint32_t>(nowUs);
    std::array<uint8_t, kMaxPacketPayload> buffer{};
    const std::size_t size = encode(hello, buffer);
    transport_.send(kServerPeer, Channel::Reliable, std::span<const uint8_t>(buffer).first(size));
}

void PredictedClient::sendDueInputs(int64_t nowUs)
{
    if (!synced_ || !connected_) {
        return;
    }
    // The placeholder's tick clock: syncTick_ began when the first snapshot arrived, and a tick lasts 1/60 s.
    const auto due = syncTick_ + static_cast<sim::Tick>((nowUs - syncUs_) * sim::kTickHz / kUsPerSecond);
    for (; nextInputTick_ <= due; ++nextInputTick_) {
        const sim::InputCmd cmd = input_ ? input_(predicted_, seat_, nextInputTick_) : sim::InputCmd{};
        std::array<uint8_t, kInputBytes> bytes{};
        bytes[0] = static_cast<uint8_t>(MessageType::InputUp);
        writeU32(std::span(bytes).subspan<1, 4>(), nextInputTick_);
        bytes[5] = static_cast<uint8_t>(cmd.steer);
        bytes[6] = static_cast<uint8_t>(cmd.throttle);
        bytes[7] = cmd.buttons;
        bytes[8] = cmd.charge;
        transport_.send(kServerPeer, Channel::Inputs, bytes);
    }
}

} // namespace kr::net
