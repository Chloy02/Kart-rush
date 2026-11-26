// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/server/MatchServer.hpp"

#include "core/BuildFingerprint.hpp"
#include "core/Log.hpp"
#include "net/model/InputPipeline.hpp"
#include "net/model/SnapshotCodec.hpp"
#include "net/model/Wire.hpp"
#include "sim/Quantization.hpp"
#include "sim/StateCodec.hpp"
#include "sim/Step.hpp"
#include "sim/world/EntityState.hpp"
#include "sim/world/PhysicsWorld.hpp"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace kr::net {

namespace {

constexpr int64_t kUsPerSecond = 1'000'000;

// What the codec takes as a baseline: a snapshot 2 to 126 ticks before S (SnapshotCodec.cpp keeps these to itself, and
// in a release build a violation returns "does not fit", which would be mistaken for an oversize delta).
constexpr sim::Tick kMinBaselineAgeTicks = 2, kMaxBaselineAgeTicks = 126;
static_assert(kMinBaselineAgeTicks == sim::kQuantizeEveryTicks);
static_assert((kBaselineRing - 1) * sim::kQuantizeEveryTicks <= kMaxBaselineAgeTicks,
              "every snapshot still in the ring is an age the codec takes");

// "Newest held input - S" is an s8 on the wire, and -128 is its "none": [-127, 127] only (Wire.hpp, Task 14).
constexpr int64_t kAckOffsetMin = -127, kAckOffsetMax = 127;
// A relay run's first tick is an s8 offset from S (InputPipeline.hpp): [-128, 127].
constexpr int64_t kRelayOffsetMin = -128, kRelayOffsetMax = 127;

void sendReject(Transport& transport, PeerId peer, RejectReason reason)
{
    std::array<uint8_t, kMaxPacketPayload> buffer{};
    const std::size_t size = encode(Reject{reason}, buffer);
    transport.send(peer, Channel::Reliable, std::span<const uint8_t>(buffer).first(size));
}

// The form an event has on the wire (SnapshotCodec.cpp's canonicalEvent, which asserts it in debug builds only): what a
// client's decoder rebuilds, so that its ledger and ours agree. The sim emits only these; this is the check that a
// release build, which has no assert, never writes anything else.
[[nodiscard]] bool isWireCanonical(const sim::SimEvent& e)
{
    if (e.reserved != 0) {
        return false;
    }
    switch (e.kind) {
    case sim::EventKind::KartBump:
        return e.seatA < sim::kMaxKarts && e.seatB < sim::kMaxKarts && e.entity == 0;
    case sim::EventKind::EntitySpawned:
    case sim::EventKind::EntityDespawned:
    case sim::EventKind::EntityEvicted:
        return (e.entity >> 24) < sim::kMaxKarts && e.seatA == sim::ownerOf(sim::EntityId{e.entity}) &&
               e.seatB == sim::kNoSeat;
    case sim::EventKind::EntityHitKart:
        return e.seatA < sim::kMaxKarts && (e.entity >> 24) < sim::kMaxKarts && e.seatB == sim::kNoSeat;
    case sim::EventKind::KartWrecked: // M3: on the wire from protocol 2 (M3 Task 2, which replaces this check)
    case sim::EventKind::LootPicked:
        return false;
    }
    return false;
}

} // namespace

MatchServer::MatchServer(MatchConfig cfg, Transport& transport, const Clock& clock)
    : cfg_(std::move(cfg)), transport_(transport), clock_(clock),
      sim_(cfg_.arena, cfg_.handling, cfg_.matchSeed, cfg_.rules)
{
}

MatchServer::~MatchServer() = default;

sim::Tick MatchServer::tick() const
{
    return sim_.state().tick;
}

const sim::WorldState& MatchServer::state() const
{
    return sim_.state();
}

bool MatchServer::started() const
{
    return started_;
}

void MatchServer::setTickObserver(TickObserver observer)
{
    observer_ = std::move(observer);
}

uint32_t MatchServer::eventsDroppedInStep() const
{
    return eventsDropped_;
}

uint64_t MatchServer::ownerThreadViolations() const
{
    return sim_.physics()->ownerThreadViolations();
}

std::vector<ClientLinkStats> MatchServer::linkStats() const
{
    std::vector<ClientLinkStats> all;
    for (const Seat& seat : seats_) {
        if (seat.kind != Seat::Kind::Client) {
            continue;
        }
        ClientLinkStats s = seat.stats;
        s.droppedInputs = seat.inputs.droppedInputs();
        s.eventOverflow = seat.outbox.overflow();
        s.eventsResent = seat.outbox.resent();
        s.pendingEventsHighWater = seat.outbox.pendingHighWater();
        s.pendingEvents = seat.outbox.pending();
        all.push_back(s);
    }
    return all;
}

int MatchServer::occupiedCount() const
{
    return static_cast<int>(
        std::count_if(seats_.begin(), seats_.end(), [](const Seat& s) { return s.kind != Seat::Kind::Empty; }));
}

uint8_t MatchServer::occupiedMask() const
{
    uint8_t mask = 0;
    for (std::size_t i = 0; i < seats_.size(); ++i) {
        if (seats_[i].kind != Seat::Kind::Empty) {
            mask = static_cast<uint8_t>(mask | (1u << i));
        }
    }
    return mask;
}

MatchServer::Seat* MatchServer::clientOf(PeerId peer)
{
    const auto it = std::find_if(seats_.begin(), seats_.end(), [peer](const Seat& s) {
        return s.kind == Seat::Kind::Client && s.connected && s.peer == peer;
    });
    return it == seats_.end() ? nullptr : &*it;
}

// ---- the pump ----

void MatchServer::pump()
{
    const int64_t now = clock_.nowUs();
    TransportEvent event;
    while (transport_.poll(event)) {
        receive(event, now);
    }
    startIfReady(now);
    if (!started_) {
        return;
    }
    // Tick S is due at startUs_ + S / 60 s, exactly: the last due tick is floor(elapsed x 60 / 1 s).
    const int64_t lastDue = (now - startUs_) * sim::kTickHz / kUsPerSecond;
    for (int run = 0; run < kMaxCatchUpTicksPerPump && static_cast<int64_t>(tick()) <= lastDue; ++run) {
        runTick(now);
    }
}

void MatchServer::receive(const TransportEvent& event, int64_t nowUs)
{
    const PeerId peer = event.packet.peer;
    switch (event.type) {
    case TransportEventType::Connected:
        break; // the client says Hello next
    case TransportEventType::Disconnected:
        onDisconnected(peer);
        break;
    case TransportEventType::Received: {
        const std::span<const uint8_t> bytes = event.packet.view();
        const std::optional<MessageType> type = peekType(bytes);
        Seat* seat = clientOf(peer);
        if (type == MessageType::Hello && event.packet.channel == Channel::Reliable) {
            onHello(peer, bytes);
        } else if (type == MessageType::InputUp && event.packet.channel == Channel::Inputs && seat != nullptr) {
            onInputUp(*seat, bytes, nowUs);
        } else if (seat != nullptr) {
            // A seated client sends Hello once and then InputUps on Inputs: anything else is not the protocol.
            ++seat->stats.malformedPackets;
        } else {
            KR_LOG_DEBUG("match server: dropped a packet from unseated peer %u", static_cast<unsigned>(peer));
        }
        break;
    }
    }
}

void MatchServer::onHello(PeerId peer, std::span<const uint8_t> bytes)
{
    Hello hello;
    // A malformed Hello, or a second one from a seated client, is dropped.
    if (!decode(bytes, hello) || clientOf(peer) != nullptr) {
        return;
    }
    if (hello.protocolVersion != kProtocolVersion || hello.buildFingerprint != core::kBuildFingerprint) {
        KR_LOG_DEBUG("match server: peer %u runs another protocol or build", static_cast<unsigned>(peer));
        sendReject(transport_, peer, RejectReason::VersionMismatch);
        return;
    }
    const auto offered = seats_.begin() + std::min<std::ptrdiff_t>(cfg_.maxSeats, sim::kMaxKarts);
    const auto freeSeat =
        std::find_if(seats_.begin(), offered, [](const Seat& s) { return s.kind == Seat::Kind::Empty; });
    if (freeSeat == offered) {
        sendReject(transport_, peer, RejectReason::MatchFull);
        return;
    }
    const auto seat = static_cast<uint8_t>(freeSeat - seats_.begin());
    freeSeat->kind = Seat::Kind::Client;
    freeSeat->connected = true;
    freeSeat->peer = peer;
    freeSeat->stats.seat = seat;
    placeSeat(seat);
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

void MatchServer::placeSeat(uint8_t seat)
{
    // placeAtSpawn pins the simulation's floating-point state itself: the position becomes sim state (ADR-002 rule 4).
    sim::placeAtSpawn(sim_.state().karts[seat], cfg_.handling, sim_.physics()->spawns()[seat]);
    joinedSinceLastTick_ = static_cast<uint8_t>(joinedSinceLastTick_ | (1u << seat));
}

void MatchServer::onInputUp(Seat& seat, std::span<const uint8_t> bytes, int64_t nowUs)
{
    InputUpMsg msg;
    if (!decode(bytes, msg)) {
        ++seat.stats.malformedPackets;
        return;
    }
    seat.inputs.receive(msg.inputs, tick());
    seat.echoMs = msg.timeMs;
    if (!msg.ackedSnapshot) {
        return;
    }
    const sim::Tick acked = *msg.ackedSnapshot;
    // Delivered events are forgotten, and the ack is a round-trip sample, on the one clock every outbox call uses.
    seat.outbox.onAck(acked, nowUs);
    // Only a snapshot the ring still holds can be a baseline, and only a newer one replaces the baseline we have, so
    // a hostile or reordered ack can neither point at a tick we never sent nor take a client back.
    if (ringAt(acked) != nullptr && (!seat.acked || acked > *seat.acked)) {
        seat.acked = acked;
    }
}

void MatchServer::onDisconnected(PeerId peer)
{
    // The seat stays occupied and idles, its levels repeating (contract item 7); its outbox is emptied and no longer
    // fed, as there is no one left to deliver to (m15).
    if (Seat* seat = clientOf(peer)) {
        seat->connected = false;
        seat->outbox.clear();
    }
}

// ---- seats and the start ----

void MatchServer::setSeatBrain(uint8_t seat, SeatBrain brain)
{
    // Brains are planned 12 ticks ahead from the tick-0 state when the match starts (startIfReady), so one that arrives
    // later would have no inputs for its first 12 ticks. Nothing in M1 needs it: the plan sets brains before the start.
    if (started_ || seat >= std::min<int>(cfg_.maxSeats, sim::kMaxKarts) || seats_[seat].kind != Seat::Kind::Empty ||
        !brain) {
        KR_LOG_ERROR("match server: seat %u cannot take a brain (after the start, taken or out of range)",
                     static_cast<unsigned>(seat));
        return;
    }
    seats_[seat].kind = Seat::Kind::Brain;
    seats_[seat].brain = std::move(brain);
    placeSeat(seat);
}

void MatchServer::planBrain(uint8_t seat, sim::Tick planTick)
{
    InputRun run;
    run.firstTick = planTick;
    run.count = 1;
    run.cmds[0] = seats_[seat].brain(sim_.state(), seat, planTick);
    // receive() canonicalises it, as it does a client's.
    seats_[seat].inputs.receive(run, tick());
}

void MatchServer::startIfReady(int64_t nowUs)
{
    // At least one seat: a match of nobody has no use for a clock.
    if (started_ || occupiedCount() < std::max<int>(cfg_.expectedSeats, 1)) {
        return;
    }
    started_ = true;
    startUs_ = nowUs;
    // Every brain plans ticks 0-11 from the tick-0 state, so that tick 0 has its input and its first 12 held ones (M2).
    for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        if (seats_[seat].kind == Seat::Kind::Brain) {
            for (int ahead = 0; ahead < kBotPlanAheadTicks; ++ahead) {
                planBrain(seat, static_cast<sim::Tick>(ahead));
            }
        }
    }
}

// ---- one tick ----

void MatchServer::runTick(int64_t nowUs)
{
    const sim::Tick s = tick();
    // 1. Brains plan S + 12.
    for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        if (seats_[seat].kind == Seat::Kind::Brain) {
            planBrain(seat, s + kBotPlanAheadTicks);
        }
    }
    // 2. Each occupied seat's input for S: exactly what was tagged for it, or the levels. The canonical form is what
    // the snapshot echoes, so it is also what the sim runs on: the two can never differ.
    std::array<AppliedInput, sim::kMaxKarts> applied{};
    std::array<sim::InputCmd, sim::kMaxKarts> cmds{};
    for (std::size_t seat = 0; seat < seats_.size(); ++seat) {
        if (seats_[seat].kind != Seat::Kind::Empty) {
            applied[seat] = seats_[seat].inputs.take(s);
            applied[seat].cmd = canonicalInput(applied[seat].cmd);
            cmds[seat] = applied[seat].cmd;
        }
    }
    // 3. A snapshot tick: quantise, once, and send.
    const bool snapshotTick = s % sim::kQuantizeEveryTicks == 0;
    if (snapshotTick) {
        // quantizeNow() on an odd tick, or on a tick that is not the state's own, would in a release build log and send
        // the quantisation of an un-applied state, and every client would mismatch. ticksRun_ is kept apart from the
        // state's tick, so this fails if anything but runTick() has moved the state's clock.
        assert(s % sim::kQuantizeEveryTicks == 0 && s == ticksRun_);
        // The first call at S is the one that counts: a second one on a marked tick returns quantize() of the
        // already-dequantised state, which is not always what was sent (Quantization.hpp). The ring keeps this one.
        RingSlot& slot = ring_[(s / sim::kQuantizeEveryTicks) % kBaselineRing];
        slot.q = sim_.quantizeNow();
        slot.valid = true;
        sendSnapshots(s, applied, nowUs);
    }
    // 4. Step.
    ServerTickRecord record;
    record.tick = s;
    record.applied = applied;
    record.occupiedSeats = occupiedMask();
    record.joinedSeats = std::exchange(joinedSinceLastTick_, uint8_t{0});
    if (observer_) {
        record.hashAtTick = sim::hashWorld(sim_.state()); // at the start of the tick, after quantisation
    }
    events_.clear();
    sim_.advance(cmds, events_);
    eventsDropped_ += events_.dropped;
    if (observer_) {
        observer_(record, events_.view());
    }
    for (Seat& seat : seats_) {
        if (seat.kind != Seat::Kind::Client || !seat.connected) {
            continue;
        }
        for (const sim::SimEvent& e : events_.view()) {
            assert(isWireCanonical(e));
            if (isWireCanonical(e)) {
                seat.outbox.push(e);
            } else {
                KR_LOG_ERROR("match server: an event of kind %u is not in wire form: dropped",
                             static_cast<unsigned>(e.kind));
            }
        }
    }
    ++ticksRun_;
    // 5. An odd tick: the relay.
    if (!snapshotTick) {
        sendRelays(s);
    }
}

// ---- snapshots ----

const sim::QuantizedWorld* MatchServer::ringAt(sim::Tick tick) const
{
    const RingSlot& slot = ring_[(tick / sim::kQuantizeEveryTicks) % kBaselineRing];
    return slot.valid && slot.q.tick == tick ? &slot.q : nullptr;
}

const sim::QuantizedWorld* MatchServer::baselineFor(const Seat& seat, sim::Tick s) const
{
    if (!seat.acked || *seat.acked >= s) {
        return nullptr;
    }
    // The codec takes an even 2..126; ask for it here, since it does not return "bad age" and in a release build the
    // answer would read as "does not fit" and be counted as an oversize fallback. An ack equal to S (a hostile
    // client's, naming the snapshot we are about to send) is age 0.
    const sim::Tick age = s - *seat.acked;
    if (age < kMinBaselineAgeTicks || age > kMaxBaselineAgeTicks || age % sim::kQuantizeEveryTicks != 0) {
        return nullptr;
    }
    return ringAt(*seat.acked);
}

void MatchServer::sendSnapshots(sim::Tick s, const std::array<AppliedInput, sim::kMaxKarts>& applied, int64_t nowUs)
{
    // What is the same for every client, built once: the world and the inputs. Only the lead, the ack, the echo and
    // the events differ per client.
    content_.header = SnapshotHeader{};
    content_.header.tick = s;
    content_.state = *ringAt(s);
    SnapshotInputs& inputs = content_.inputs;
    inputs = SnapshotInputs{};
    for (std::size_t seat = 0; seat < seats_.size(); ++seat) {
        if (seats_[seat].kind != Seat::Kind::Empty) {
            inputs.occupiedSeats = static_cast<uint8_t>(inputs.occupiedSeats | (1u << seat));
            inputs.appliedAtTick[seat] = applied[seat];
            inputs.held[seat] = seats_[seat].inputs.heldAfter(s);
        }
    }
    for (Seat& seat : seats_) {
        if (seat.kind == Seat::Kind::Client && seat.connected) {
            sendSnapshot(seat, s, nowUs);
        }
    }
}

void MatchServer::sendSnapshot(Seat& seat, sim::Tick s, int64_t nowUs)
{
    const sim::QuantizedWorld* baseline = baselineFor(seat, s);
    // At most one full set a second (ADR-004), except for a client that has never acked a snapshot (R19): the set that
    // would have given it its baseline may have been lost, and it gets a full set again once the last is a resend
    // timeout old (283 ms before its first RTT sample), or a second if that is sooner.
    const int64_t gapUs = seat.acked ? kUsPerSecond : std::min(kUsPerSecond, seat.outbox.resendTimeoutUs());
    const bool fullAllowed = !seat.lastFullUs || nowUs - *seat.lastFullUs >= gapUs;
    if (baseline == nullptr && !fullAllowed) {
        ++seat.stats.skippedSnapshots; // no baseline, and a full set went out less than gapUs ago
        return;
    }

    SnapshotHeader& header = content_.header;
    header.baselineTick = baseline != nullptr ? baseline->tick : kNoBaseline;
    header.inputLead = seat.inputs.leadTicks();
    // The wire holds [S - 127, S + 127] for the newest input held: nothing for "none" (newestReceived() is 0 before the
    // first input), and nothing for one that has fallen further behind.
    const sim::Tick newest = seat.inputs.newestReceived();
    const int64_t offset = int64_t{newest} - int64_t{s};
    header.ackedInputTick = newest != 0 && offset >= kAckOffsetMin && offset <= kAckOffsetMax
                                ? std::optional<sim::Tick>(newest)
                                : std::nullopt;
    header.echoTimeMs = seat.echoMs;
    // One dueEvents per snapshot sent, with the markSent on the same S and the same clock reading: the events that come
    // out are those this snapshot will carry (a delta that turns into full parts carries the same ones).
    content_.eventCount = seat.outbox.dueEvents(s, nowUs, content_.events);

    if (baseline != nullptr) {
        const DeltaEncodeResult r = encodeDeltaSnapshot(content_, *baseline, packet_);
        if (r.fits) {
            if (transport_.send(seat.peer, Channel::Snapshots, std::span<const uint8_t>(packet_).first(r.size))) {
                markSnapshotSent(seat, s, nowUs, r.eventsWritten);
                ++seat.stats.deltaSnapshots;
            }
            return;
        }
        // Even with no events the delta is over the packet limit: a snapshot is never skipped for size and never
        // leaves out world state, so the client gets the whole world in parts, within the one-per-second rule too.
        ++seat.stats.oversizeFallbacks;
    }
    sendFullParts(seat, s, nowUs);
}

void MatchServer::sendFullParts(Seat& seat, sim::Tick s, int64_t nowUs)
{
    if (!encodeFullSnapshot(content_, parts_)) {
        KR_LOG_ERROR("match server: the world at tick %u does not fit a full snapshot", static_cast<unsigned>(s));
        return;
    }
    for (int p = 0; p < parts_.count; ++p) {
        const auto i = static_cast<std::size_t>(p);
        const std::span<const uint8_t> part = std::span<const uint8_t>(parts_.bytes[i]).first(parts_.sizes[i]);
        if (!transport_.send(seat.peer, Channel::Snapshots, part)) {
            return; // the peer is gone: its Disconnected is on the way, and a snapshot that did not go is not marked
        }
    }
    seat.lastFullUs = nowUs;
    // Part 0 carries the events, so they count as sent, once, however many parts there are.
    markSnapshotSent(seat, s, nowUs, parts_.eventsWritten);
    ++seat.stats.fullSnapshots;
}

void MatchServer::markSnapshotSent(Seat& seat, sim::Tick s, int64_t nowUs, int eventsWritten)
{
    // The outbox learns which of the events dueEvents() handed over rode in this snapshot (the rest stay due), and the
    // link's counters take the snapshot's lead and what did not fit. Both kinds of snapshot end here.
    seat.outbox.markSent(s, nowUs, eventsWritten);
    seat.stats.deferredEvents += static_cast<uint32_t>(content_.eventCount - eventsWritten);
    seat.stats.lastLead = content_.header.inputLead;
}

// ---- the relay ----

void MatchServer::sendRelays(sim::Tick s)
{
    for (std::size_t client = 0; client < seats_.size(); ++client) {
        Seat& to = seats_[client];
        if (to.kind != Seat::Kind::Client || !to.connected) {
            continue;
        }
        InputRelayMsg relay;
        relay.serverTick = s;
        for (std::size_t seat = 0; seat < seats_.size(); ++seat) {
            if (seat == client || seats_[seat].kind == Seat::Kind::Empty) {
                continue;
            }
            // The cursor moves whether or not the run is sent, so a run that cannot be is lost, not retried.
            const InputRun run = seats_[seat].inputs.takeNewSinceLastRelay(static_cast<uint8_t>(client));
            if (run.count == 0) {
                continue;
            }
            // encode() refuses the whole relay for one run whose offset the wire cannot hold, and a late joiner is
            // handed such a run by a seat that has been idle for a while: a stale input is of no use to it.
            const int64_t offset = int64_t{run.firstTick} - int64_t{s};
            if (offset < kRelayOffsetMin || offset > kRelayOffsetMax) {
                continue;
            }
            RelayRun& out = relay.runs[static_cast<std::size_t>(relay.runCount++)];
            out.seat = static_cast<uint8_t>(seat);
            out.inputs = run;
        }
        const std::size_t size = encode(relay, packet_);
        assert(size > 0);
        // Sent even when it carries nothing: it is the per-tick packet of the odd ticks (contract item 3).
        if (size > 0 && transport_.send(to.peer, Channel::Inputs, std::span<const uint8_t>(packet_).first(size))) {
            ++to.stats.relays;
        }
    }
}

} // namespace kr::net
