// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The client loop, in this fixed order (Task 21):
//   1. drain      Welcome, Reject, relays and snapshots. Every complete snapshot is processed at once (acks, lead, the
//                 inputs it carries, the events it confirms), and the newest is kept for step 2.
//   2. reconcile  the first complete snapshot puts the client on the timeline (restore, replay to the first predicted
//                 tick). A later one is compared with the history: on a mismatch of state or of an input, restore and
//                 replay. One that is out of the history, or ahead of the client, is a resync.
//   3. resync     more than 8 ticks due, or a last known lead beyond +-16, restarts from the newest snapshot.
//   4. ticks      for each due tick: sample the input, quantise, push history, step, ledger, send InputUp, smooth.
// A replay never samples the input source: it steps the ticks on what the client already recorded, on what the server
// has said, and on guesses.
#include "net/client/PredictedClient.hpp"

#include "core/BuildFingerprint.hpp"
#include "core/Log.hpp"
#include "net/model/SnapshotCodec.hpp"
#include "net/model/Wire.hpp"
#include "sim/StateCodec.hpp"
#include "sim/world/PhysicsWorld.hpp"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <optional>
#include <utility>

namespace kr::net {

namespace {

constexpr PeerId kServerPeer = 0;
constexpr int64_t kStallUs = 2'000'000; // no packet for this long is a stall (contract item 7)
// A longer RTT sample is clamped to this. The first predicted tick is S + ceil(SRTT) + 3 ticks, and its replay must
// stay inside the 64-tick history (kHistoryTicks), or the next snapshot would already be out of it: 900 ms is 54 ticks.
// Far beyond the playable RTT (ADR-004: 250 ms), so a clamp only ever meets a broken link or a lying echo.
constexpr int64_t kMaxRttSampleUs = 900'000;
// The server's lead is the minimum over its last 30 ticks, so for that long after the resync's first InputUp reaches it
// the report still holds samples from before the resync. Lead reports of the snapshots before the resync's first
// predicted tick + this many are ignored (Minor 3, and the review of Task 21: counting from the snapshot S instead
// ends the window about an RTT too soon, and a stale negative lead then starts a second resync).
constexpr sim::Tick kLeadWindowTicks = 30;
constexpr int64_t kSrttGainDivisor = 8; // RFC 6298's alpha = 1/8
// A pump this long after the previous one read packets that sat in the transport meanwhile, so their echoes are older
// than the link by the client's own delay, and make no RTT sample (three ticks: well above a slow frame).
constexpr int64_t kLateReadUs = 50'000;

// The client's clock in milliseconds, wrapping at 65,536: what InputUp carries and a snapshot echoes.
[[nodiscard]] uint16_t millisecondsOf(int64_t nowUs)
{
    return static_cast<uint16_t>(nowUs / 1000);
}

[[nodiscard]] const char* describe(RejectReason reason)
{
    return reason == RejectReason::MatchFull ? "the match is full" : "it runs another protocol version or build";
}

} // namespace

core::Pose interpolatePose(const core::Pose& from, const core::Pose& to, float alpha)
{
    // "Not within" rather than "beyond", as in the smoother: a non-finite position draws `to` instead of a NaN.
    if (!(core::lengthSq(to.position - from.position) <= kSnapDistance * kSnapDistance)) {
        return to;
    }
    const float t = std::clamp(alpha, 0.0f, 1.0f);
    const float s = 1.0f - t;
    const core::Quat a = from.rotation, b = to.rotation;
    // q and -q are one rotation: blending towards whichever is nearer a takes the shorter arc.
    const float u = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0.0f ? -t : t;
    // Two terms, so that alpha 0 and 1 give each end's position exactly.
    return {from.position * s + to.position * t,
            core::normalized({s * a.x + u * b.x, s * a.y + u * b.y, s * a.z + u * b.z, s * a.w + u * b.w})};
}

// The decoder is large (about 100 KB), so it is on the heap and the client stays small enough for a small stack.
static_assert(sizeof(PredictedClient) <= 64 * 1024, "keep the client small: its decoder belongs on the heap");

// The client's match seed is moot (1, Simulation's default): its first snapshot brings the server's RNG words.
PredictedClient::PredictedClient(ClientConfig cfg, Transport& transport, const Clock& clock, LocalInputSource input)
    : transport_(transport), clock_(clock), input_(std::move(input)), sim_(cfg.arena, cfg.handling, 1, cfg.rules),
      decoder_(std::make_unique<SnapshotDecoder>())
{
}

PredictedClient::~PredictedClient() = default;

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
    return sim_.state();
}

bool PredictedClient::synced() const
{
    return synced_;
}

sim::Tick PredictedClient::predictedTick() const
{
    return synced_ ? sim_.state().tick : 0;
}

uint64_t PredictedClient::ownerThreadViolations() const
{
    return sim_.physics()->ownerThreadViolations();
}

core::Vec3 PredictedClient::renderPosition(uint8_t seat) const
{
    if (seat >= sim::kMaxKarts) {
        return {};
    }
    return smoother_.renderPosition(seat, sim_.state().karts[seat].position);
}

// The tick clock starts at the first sync, so this is 0 until then.
float PredictedClient::renderAlpha(int64_t nowUs) const
{
    return tickClock_.tickProgress(nowUs);
}

core::Pose PredictedClient::renderPose(uint8_t seat, float alpha) const
{
    if (seat >= sim::kMaxKarts || sim_.state().karts[seat].active == 0) {
        return {};
    }
    return interpolatePose(previousPoses_[seat], currentPoses_[seat], alpha);
}

void PredictedClient::pump()
{
    const int64_t now = clock_.nowUs();
    lateRead_ = anyPumped_ && now - lastPumpUs_ > kLateReadUs;
    if (!anyPumped_) {
        anyPumped_ = true;
        lastPacketUs_ = now;
    }
    lastPumpUs_ = now;
    ledger_.clearActions(); // the presentation has had the previous pump's actions
    drain(now);
    if (rejected_ || !connected_) {
        return;
    }
    if (joined_ && havePending_) {
        reconcile(now);
    }
    if (synced_) {
        // A resync restarts the clock at its first predicted tick, which runs on the next pump; otherwise the due
        // ticks.
        if (tickClock_.needsResync(now)) {
            resync(now);
        } else {
            runDueTicks(now);
        }
        // Bounds the ledger (m23): the history, and the 2 s a replay or a resend can still touch a key after it.
        const sim::Tick present = sim_.state().tick;
        constexpr sim::Tick kForgetAge = kHistoryTicks + kLedgerForgetMarginTicks;
        ledger_.forgetBefore(present > kForgetAge ? present - kForgetAge : 0);
    }
    stats_.rate = tickClock_.rate();
}

// ---- 1. drain ----

void PredictedClient::drain(int64_t nowUs)
{
    TransportEvent event;
    while (transport_.poll(event)) {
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
            noteStall(nowUs, true);
            if (rejected_) {
                break;
            }
            const std::span<const uint8_t> bytes = event.packet.view();
            const std::optional<MessageType> type = peekType(bytes);
            const Channel channel = event.packet.channel;
            if (type == MessageType::Welcome && channel == Channel::Reliable) {
                onWelcome(bytes, nowUs);
            } else if (type == MessageType::Reject && channel == Channel::Reliable) {
                Reject reject;
                if (decode(bytes, reject)) {
                    rejected_ = true;
                    KR_LOG_WARN("client: the server refused to seat this client: %s", describe(reject.reason));
                } else {
                    ++stats_.malformedPackets;
                }
            } else if ((type == MessageType::Snapshot || type == MessageType::SnapshotPart) &&
                       channel == Channel::Snapshots) {
                onSnapshotPacket(bytes, nowUs);
            } else if (type == MessageType::InputRelay && channel == Channel::Inputs) {
                onRelay(bytes);
            } else {
                ++stats_.malformedPackets; // an unknown type, or a message on a channel it never travels on
            }
            break;
        }
        }
    }
    noteStall(nowUs, false);
}

// A silence of 2 s is counted once, whether the pump saw it end with a packet or still goes on.
void PredictedClient::noteStall(int64_t nowUs, bool packetArrived)
{
    if (!silenceCounted_ && nowUs - lastPacketUs_ >= kStallUs) {
        silenceCounted_ = true;
        ++stats_.stalls;
        KR_LOG_WARN("client: no packet from the server for %lld ms",
                    static_cast<long long>((nowUs - lastPacketUs_) / 1000));
    }
    if (packetArrived) {
        lastPacketUs_ = nowUs;
        silenceCounted_ = false;
    }
}

void PredictedClient::onWelcome(std::span<const uint8_t> bytes, int64_t nowUs)
{
    Welcome welcome;
    if (!decode(bytes, welcome)) {
        ++stats_.malformedPackets;
        return;
    }
    if (joined_) {
        return; // one seat per client
    }
    joined_ = true;
    seat_ = welcome.seat;
    record_.setOwnSeat(seat_);
    // The first RTT sample: Hello's time, echoed back. 32-bit arithmetic, so that the wrap cancels.
    addRttSample(static_cast<int64_t>(static_cast<uint32_t>(nowUs) - welcome.echoClientTimeUs));
    KR_LOG_INFO("client: seated at %u", static_cast<unsigned>(seat_));
}

void PredictedClient::onRelay(std::span<const uint8_t> bytes)
{
    InputRelayMsg relay;
    if (!decode(bytes, relay)) {
        ++stats_.malformedPackets;
        return;
    }
    for (int i = 0; i < relay.runCount; ++i) {
        const RelayRun& run = relay.runs[static_cast<size_t>(i)];
        for (int k = 0; k < run.inputs.count; ++k) {
            record_.setForwarded(run.seat, run.inputs.firstTick + static_cast<sim::Tick>(k),
                                 run.inputs.cmds[static_cast<size_t>(k)]);
        }
    }
}

void PredictedClient::onSnapshotPacket(std::span<const uint8_t> bytes, int64_t nowUs)
{
    SnapshotContent content;
    switch (decoder_->decode(bytes, content)) {
    case DecodeStatus::Complete:
        absorb(content, nowUs);
        break;
    case DecodeStatus::Malformed:
        ++stats_.malformedPackets;
        break;
    case DecodeStatus::Stale:
        ++stats_.staleSnapshots;
        break;
    case DecodeStatus::NeedOtherPart:   // the other parts of a full snapshot are on their way
    case DecodeStatus::MissingBaseline: // a delta against a snapshot this client does not hold: normal at the start
        break;
    }
}

// Step 4.1, for every complete snapshot, whatever it triggers. A Complete snapshot is final: the decoder keeps it as a
// baseline and newestComplete() has moved, so it is never dropped afterwards.
void PredictedClient::absorb(const SnapshotContent& content, int64_t nowUs)
{
    const SnapshotHeader& header = content.header;
    const sim::Tick s = header.tick;
    ++stats_.snapshotsApplied;
    noteEcho(header.echoTimeMs, nowUs);

    // nullopt: the server holds no input of ours near S (or none at all), so nothing is acknowledged.
    if (header.ackedInputTick) {
        sender_.ackThrough(*header.ackedInputTick);
    }
    // kLeadUnknown is never stored (TickClock ignores it too). Until a resync's own window has passed, the server's
    // 30-tick minimum still holds samples from before it, and one stale report must not start a second resync.
    if (synced_ && header.inputLead != kLeadUnknown && s >= leadIgnoreBefore_) {
        tickClock_.onLeadReport(header.inputLead);
    }

    const SnapshotInputs& inputs = content.inputs;
    for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        if (((inputs.occupiedSeats >> seat) & 1u) == 0) {
            continue;
        }
        const auto index = static_cast<size_t>(seat);
        record_.setApplied(seat, s, inputs.appliedAtTick[index].cmd);
        const InputRun& held = inputs.held[index];
        const int count = std::min(held.count, kMaxInputsPerPacket);
        for (int k = 0; k < count; ++k) {
            record_.setForwarded(seat, held.firstTick + static_cast<sim::Tick>(k), held.cmds[static_cast<size_t>(k)]);
        }
    }
    occupiedSeats_ = inputs.occupiedSeats;

    // The server repeats an event until it is acknowledged, and the client acks only newestComplete(), so a snapshot
    // that was superseded unread has its events resent: the ledger ignores a confirmed repeat. Then R6: every
    // unconfirmed prediction more than 1.5 s old is given up, for the keys no replay will judge.
    const int eventCount = std::clamp(content.eventCount, 0, static_cast<int>(content.events.size()));
    ledger_.onConfirmed(std::span<const sim::SimEvent>(content.events).first(static_cast<size_t>(eventCount)));
    ledger_.cancelUnconfirmedBefore(s > kEventCancelHorizonTicks ? s - kEventCancelHorizonTicks : 0);

    newest_ = content.state;
    newestTick_ = s;
    havePending_ = true;
}

// ---- RTT ----

void PredictedClient::addRttSample(int64_t sampleUs)
{
    const int64_t sample = std::clamp<int64_t>(sampleUs, 0, kMaxRttSampleUs);
    if (!haveSrtt_) {
        stats_.srttUs = sample; // the first sample replaces the initial value (RFC 6298)
        haveSrtt_ = true;
    } else {
        stats_.srttUs += (sample - stats_.srttUs) / kSrttGainDivisor;
    }
}

// A snapshot echoes the timeMs of the newest InputUp its server has received, in 16 bits of milliseconds. An echo older
// than our first InputUp cannot be one of ours (a server that has none yet echoes whatever it holds, and a lying one
// may say anything), so it makes no sample. Neither does one read after a late pump: after an alt-tab the queued
// snapshots look as old as the stall, which is not the link's RTT. The echo also waits for the server's next snapshot
// after the InputUp arrived, so the SRTT includes that dwell (+4 to +13 ms measured); it can cost the first predicted
// tick one tick too many, and no more.
void PredictedClient::noteEcho(uint16_t echoMs, int64_t nowUs)
{
    if (!sentInputUp_ || lateRead_) {
        return;
    }
    const auto ageMs = static_cast<uint16_t>(millisecondsOf(nowUs) - echoMs);
    const int64_t ageUs = int64_t{ageMs} * 1000;
    if (ageUs > nowUs - firstInputUpUs_ + 1000) { // one millisecond of rounding at each end
        return;
    }
    addRttSample(ageUs);
}

// ---- 2. reconcile ----

void PredictedClient::reconcile(int64_t nowUs)
{
    havePending_ = false;
    if (!synced_) {
        firstSync(nowUs);
        return;
    }
    const sim::Tick present = sim_.state().tick;
    if (newestTick_ < history_.oldest() || newestTick_ >= present) {
        resync(nowUs); // the history no longer holds S, or the server is ahead of the client
        return;
    }

    sim::WorldState fromSnapshot;
    sim::dequantize(newest_, fromSnapshot);
    const HistoryEntry* predicted = history_.find(newestTick_);
    ReplayTrigger trigger = ReplayTrigger::None;
    if (predicted == nullptr || sim::hashWorld(predicted->state) != sim::hashWorld(fromSnapshot)) {
        trigger = ReplayTrigger::StateMismatch;
    } else if (inputsDiffer(newestTick_)) {
        trigger = ReplayTrigger::InputMismatch;
    }
    logReconcile(trigger);
    if (trigger != ReplayTrigger::None) {
        replayMismatch();
    }
}

void PredictedClient::firstSync(int64_t nowUs)
{
    // S is already half an RTT old, and an input sent now needs another half to get back: the whole SRTT counts.
    const sim::Tick first = initialPredictedTick(newestTick_, stats_.srttUs);
    replayTo(first, 0); // on guesses: the client has sent nothing yet
    previousPoses_ = currentPoses_ = smoothedPoses();
    tickClock_.start(nowUs, first);
    synced_ = true;
    logReconcile(ReplayTrigger::FirstSync);
    KR_LOG_INFO("client: synced at snapshot %u, predicting from tick %u", static_cast<unsigned>(newestTick_),
                static_cast<unsigned>(first));
}

// Step 4.3: the snapshot's own state, and the inputs known now, replace the prediction from S to the present.
void PredictedClient::replayMismatch()
{
    const Positions before = positions();
    const sim::Tick present = sim_.state().tick;
    ledger_.beginReplay(newestTick_);
    replayTo(present, ++replayPass_);
    ledger_.endReplay(present); // after a backward resync, keys at or after the present are not this replay's (N2)
    stats_.replayedTicks += present - newestTick_;
    ++stats_.corrections;

    const Positions after = positions();
    for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        smoother_.onCorrection(seat, before[seat], after[seat]);
    }
    currentPoses_ = smoothedPoses(); // the smoother keeps the position where it was; the rotation may jump (D9)
    const auto own = static_cast<size_t>(seat_);
    stats_.localCorrectionMeters.push_back(core::length(after[own] - before[own]));
}

// Step 5. The newest snapshot is restored whatever its age, and the recorded inputs are reused for every tick up to
// newestRecorded(), so a resync that moves the clock back never asks the source for a tick twice (finding 25).
void PredictedClient::resync(int64_t nowUs)
{
    const Positions before = positions();
    const sim::Tick first = initialPredictedTick(newestTick_, stats_.srttUs);
    ledger_.beginReplay(newestTick_);
    replayTo(first, ++replayPass_);
    // N2: the clock runs the ticks from `first` again, and they meet their keys then, so they are not judged here. A
    // key that the re-run does not emit is left to R6's horizon.
    ledger_.endReplay(first);
    stats_.replayedTicks += first - newestTick_;

    // The jump is counted, and no offset from before it is left to be dragged across the arena (R7). Every kart: a
    // resync moves them all.
    const Positions after = positions();
    for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        smoother_.onCorrection(seat, before[seat], after[seat]);
    }
    previousPoses_ = currentPoses_ = smoothedPoses(); // a snap, as R7 has it
    tickClock_.resync(nowUs, first);
    leadIgnoreBefore_ = first + kLeadWindowTicks;
    ++stats_.resyncs;
    logReconcile(ReplayTrigger::Resync);
    KR_LOG_WARN("client: resync from snapshot %u to tick %u", static_cast<unsigned>(newestTick_),
                static_cast<unsigned>(first));
}

void PredictedClient::logReconcile(ReplayTrigger trigger)
{
    if (reconcileLog_) {
        reconcileLog_(ReconcileRecord{newestTick_, lastReconciled_, trigger});
    }
    lastReconciled_ = newestTick_;
}

bool PredictedClient::inputsDiffer(sim::Tick from) const
{
    const sim::Tick present = sim_.state().tick;
    for (sim::Tick t = from; t < present; ++t) {
        const HistoryEntry* entry = history_.find(t);
        if (entry == nullptr) {
            return true;
        }
        for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
            if (record_.best(seat, t).cmd != entry->inputsUsed[seat]) {
                return true;
            }
        }
    }
    return false;
}

// ---- stepping ----

PredictedClient::Gathered PredictedClient::gather(sim::Tick tick) const
{
    Gathered g;
    for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        const InputRecord::Lookup best = record_.best(seat, tick);
        g.inputs[seat] = best.cmd;
        if (best.guessed && ((occupiedSeats_ >> seat) & 1u) != 0) {
            g.guessedSeats = static_cast<uint8_t>(g.guessedSeats | (1u << seat));
        }
    }
    return g;
}

// One tick, as the server runs it: an even tick is quantised first, so that the history holds the state the snapshot at
// that tick will carry, and then the tick is stepped. A restored tick is already marked as quantised, so quantizeNow()
// does nothing there; and a replay quantises every later even tick before it writes history (finding 7), or the next
// snapshot would find a state the server never had.
void PredictedClient::stepTick(sim::Tick tick, const Gathered& in, uint32_t pass)
{
    assert(sim_.state().tick == tick);
    if (tick % sim::kQuantizeEveryTicks == 0) {
        sim_.quantizeNow(); // the code is the server's business; only the state's rounding matters here
    }
    anyRun_ = true;
    highestRun_ = std::max(highestRun_, tick);
    HistoryEntry& entry = history_.push(tick);
    entry.state = sim_.state();
    entry.inputsUsed = in.inputs;
    entry.guessedSeats = in.guessedSeats;
    if (tickLog_) {
        TickLogEntry log;
        log.tick = tick;
        log.used = in.inputs;
        log.guessedSeats = in.guessedSeats;
        log.occupiedSeats = occupiedSeats_;
        log.hashAtTick = sim::hashWorld(entry.state);
        log.pass = pass;
        tickLog_(log);
    }

    events_.clear(); // once per tick, and `dropped` is read before the next clear
    sim_.advance(in.inputs, events_);
    if (pass == 0) {
        stats_.eventsDropped += events_.dropped;
    }
    ledger_.onPredicted(tick, events_.view());
}

void PredictedClient::replayTo(sim::Tick to, uint32_t pass)
{
    sim_.restore(newest_);
    for (sim::Tick tick = newestTick_; tick < to; ++tick) {
        stepTick(tick, gather(tick), pass);
    }
}

PredictedClient::Positions PredictedClient::positions() const
{
    Positions p{};
    for (size_t seat = 0; seat < p.size(); ++seat) {
        p[seat] = sim_.state().karts[seat].position;
    }
    return p;
}

PredictedClient::Poses PredictedClient::smoothedPoses() const
{
    Poses p{};
    for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        p[seat] = {renderPosition(seat), core::normalized(sim_.state().karts[seat].orientation)};
    }
    return p;
}

// ---- 3 and 4. the due ticks ----

void PredictedClient::runDueTicks(int64_t nowUs)
{
    // consume() does not check that a tick is due, so it stays inside this loop.
    while (tickClock_.dueTicks(nowUs) > 0) {
        runTick(tickClock_.consume(), nowUs);
    }
}

void PredictedClient::runTick(sim::Tick tick, int64_t nowUs)
{
    sim::InputCmd own;
    if (anyRecorded_ && tick <= sender_.newestRecorded()) {
        // Sent already, so never sampled again (finding 25): the first value is the one the server has. A tick that the
        // 64-tick window has dropped falls back to a guess.
        own = sender_.at(tick).value_or(record_.best(seat_, tick).cmd);
    } else {
        own = canonicalInput(input_ ? input_(sim_.state(), seat_, tick) : sim::InputCmd{});
        sender_.record(tick, own);
        anyRecorded_ = true;
    }
    record_.setOwn(tick, own); // the same canonical value as the record and the step use (Minor 5)

    // A tick that a resync took the clock back across is run again: a replay's pass, not a first run's.
    stepTick(tick, gather(tick), anyRun_ && tick <= highestRun_ ? replayPass_ : 0);
    sendInputUp(nowUs);
    smoother_.advanceTick();
    previousPoses_ = currentPoses_;
    currentPoses_ = smoothedPoses();
}

void PredictedClient::sendInputUp(int64_t nowUs)
{
    if (!anyRecorded_) {
        return;
    }
    InputUpMsg msg;
    msg.inputs = sender_.unacked();
    if (msg.inputs.count == 0) {
        // Everything recorded is acknowledged, as after a backward resync: still send the newest as a run of 1, so that
        // the ack and the time keep flowing (an InputUp cannot hold none).
        const sim::Tick newest = sender_.newestRecorded();
        msg.inputs.firstTick = newest;
        msg.inputs.count = 1;
        msg.inputs.cmds[0] = sender_.at(newest).value_or(sim::InputCmd{});
    }
    const sim::Tick acked = decoder_->newestComplete();
    if (acked != kNoBaseline) {
        msg.ackedSnapshot = acked;
    }
    msg.timeMs = millisecondsOf(nowUs);

    std::array<uint8_t, kMaxInputUpBytes> buffer{};
    const size_t size = encode(msg, buffer);
    if (size == 0) {
        KR_LOG_ERROR("client: an InputUp could not be encoded");
        return;
    }
    transport_.send(kServerPeer, Channel::Inputs, std::span<const uint8_t>(buffer).first(size));
    if (!sentInputUp_) {
        sentInputUp_ = true;
        firstInputUpUs_ = nowUs;
    }
}

void PredictedClient::sendHello(int64_t nowUs)
{
    Hello hello;
    hello.buildFingerprint = core::kBuildFingerprint;
    // Truncated to 32 bits, so it wraps every 71 minutes; only differences of it are ever used.
    hello.clientTimeUs = static_cast<uint32_t>(nowUs);
    std::array<uint8_t, kMaxPacketPayload> buffer{};
    const size_t size = encode(hello, buffer);
    transport_.send(kServerPeer, Channel::Reliable, std::span<const uint8_t>(buffer).first(size));
}

} // namespace kr::net
