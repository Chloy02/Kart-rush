// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/model/InputPipeline.hpp"

#include <algorithm>
#include <limits>

namespace kr::net {

namespace {

constexpr uint8_t kButtonBits = 0x7; // kFireHeld, kFirePressed, kFireReleased: the u3 on the wire
constexpr uint8_t kEdgeBits = sim::kFirePressed | sim::kFireReleased;
constexpr uint32_t kNoAck = 255; // InputUp's ackAge for no ack (none, or 255 ticks or more behind)
constexpr int kInputUpCountBits = 4;
constexpr int kRelayOffsetBits = 8;
constexpr int kRelayCountBits = 2;
constexpr int64_t kRelayOffsetMin = -128;
constexpr int64_t kRelayOffsetMax = 127;
constexpr uint64_t kTickMax = std::numeric_limits<sim::Tick>::max();

// The field widths above are tied to the constants they must hold, so that raising a constant fails the build instead
// of truncating on the wire: the relay's seat mask is a u8 (writeBits(mask, 8)), an InputUp's count is a u4, and a
// relay run's count is stored as count - 1 in a u2.
static_assert(sim::kMaxKarts <= 8);
static_assert(kMaxInputsPerPacket < (1 << kInputUpCountBits));
static_assert(kMaxRelayInputsPerSeat <= (1 << kRelayCountBits));

[[nodiscard]] constexpr uint8_t typeByte(MessageType type)
{
    return static_cast<uint8_t>(type);
}

// Whether the reader is at the end of a message: all that is left is under a byte, and it is zero padding. A packet
// longer than its message, or with a stray bit in the padding, is not that message.
[[nodiscard]] bool endsCleanly(BitReader& r)
{
    const size_t left = r.bitsRemaining();
    if (r.failed() || left >= 8) {
        return false;
    }
    return left == 0 || (r.readBits(static_cast<int>(left)) == 0 && !r.failed());
}

} // namespace

sim::InputCmd canonicalInput(sim::InputCmd c)
{
    c.steer = std::max<int8_t>(c.steer, -127);
    c.throttle = std::max<int8_t>(c.throttle, -127);
    c.buttons = static_cast<uint8_t>(c.buttons & kButtonBits);
    if ((c.buttons & sim::kFireReleased) == 0) {
        c.charge = 0;
    }
    return c;
}

void writeInputCmd(BitWriter& w, sim::InputCmd c)
{
    c = canonicalInput(c);
    w.writeSigned(c.steer, 8);
    w.writeSigned(c.throttle, 8);
    w.writeBits(c.buttons, 3);
    if ((c.buttons & sim::kFireReleased) != 0) {
        w.writeBits(c.charge, 8);
    }
}

sim::InputCmd readInputCmd(BitReader& r)
{
    sim::InputCmd c;
    c.steer = static_cast<int8_t>(r.readSigned(8));
    c.throttle = static_cast<int8_t>(r.readSigned(8));
    c.buttons = static_cast<uint8_t>(r.readBits(3));
    if ((c.buttons & sim::kFireReleased) != 0) {
        c.charge = static_cast<uint8_t>(r.readBits(8));
    }
    // -128 is a pattern only a peer that is not ours writes; canonicalInput gives it the nearest legal value.
    return canonicalInput(c);
}

void writeCmdSeq(BitWriter& w, std::span<const sim::InputCmd> cmds)
{
    for (size_t i = 0; i < cmds.size(); ++i) {
        if (i > 0) {
            // Compared in canonical form: two raw commands that the wire cannot tell apart are the same command.
            const bool same = canonicalInput(cmds[i]) == canonicalInput(cmds[i - 1]);
            w.writeBool(same);
            if (same) {
                continue;
            }
        }
        writeInputCmd(w, cmds[i]);
    }
}

bool readCmdSeq(BitReader& r, std::span<sim::InputCmd> cmds)
{
    for (size_t i = 0; i < cmds.size(); ++i) {
        if (i > 0) {
            const bool same = r.readBool();
            if (r.failed()) {
                return false;
            }
            if (same) {
                cmds[i] = cmds[i - 1];
                continue;
            }
        }
        const sim::InputCmd c = readInputCmd(r);
        if (r.failed()) {
            return false;
        }
        cmds[i] = c;
    }
    return !r.failed();
}

// ---- InputUp ----

size_t encode(const InputUpMsg& m, std::span<uint8_t> out)
{
    const InputRun& run = m.inputs;
    if (run.count < 1 || run.count > kMaxInputsPerPacket) {
        return 0;
    }
    const uint64_t newest = uint64_t{run.firstTick} + static_cast<uint64_t>(run.count - 1);
    if (newest > kTickMax) {
        return 0;
    }
    // An ack later than the newest input has no age (it would be negative), so it is sent as none. A client's ack is
    // always older than the inputs it is still predicting, so this is only a broken caller.
    uint32_t ackAge = kNoAck;
    if (m.ackedSnapshot && *m.ackedSnapshot <= newest) {
        ackAge = static_cast<uint32_t>(std::min<uint64_t>(newest - *m.ackedSnapshot, kNoAck));
    }

    // Written to a scratch buffer of the format's largest size and copied out only if it fits, so that a too-small
    // `out` is left untouched, as Wire.hpp promises.
    std::array<uint8_t, kMaxInputUpBytes> scratch{};
    BitWriter w(scratch);
    w.writeBits(typeByte(MessageType::InputUp), 8);
    w.writeBits(static_cast<uint32_t>(newest), 32);
    w.writeBits(static_cast<uint32_t>(run.count), kInputUpCountBits);
    w.writeBits(ackAge, 8);
    w.writeBits(m.timeMs, 16);
    writeCmdSeq(w, std::span<const sim::InputCmd>(run.cmds).first(static_cast<size_t>(run.count)));
    const size_t bytes = w.bytesUsed();
    if (w.overflowed() || bytes > out.size()) {
        return 0;
    }
    std::copy_n(scratch.begin(), bytes, out.begin());
    return bytes;
}

bool decode(std::span<const uint8_t> in, InputUpMsg& m)
{
    if (in.empty() || in[0] != typeByte(MessageType::InputUp)) {
        return false;
    }
    BitReader r(in.subspan(1));
    const uint32_t newest = r.readBits(32);
    const uint32_t count = r.readBits(kInputUpCountBits);
    const uint32_t ackAge = r.readBits(8);
    const uint32_t timeMs = r.readBits(16);
    if (r.failed() || count < 1 || count > static_cast<uint32_t>(kMaxInputsPerPacket)) {
        return false;
    }
    // Both ticks are counted back from the newest, and a hostile packet can put the newest anywhere: one that would
    // start, or ack, below tick 0 would wrap to a tick in the far future.
    if (newest < count - 1) {
        return false;
    }
    InputUpMsg decoded;
    decoded.inputs.count = static_cast<int>(count);
    decoded.inputs.firstTick = newest - (count - 1);
    if (ackAge != kNoAck) {
        if (ackAge > newest) {
            return false;
        }
        decoded.ackedSnapshot = newest - ackAge;
    }
    decoded.timeMs = static_cast<uint16_t>(timeMs);
    if (!readCmdSeq(r, std::span<sim::InputCmd>(decoded.inputs.cmds).first(count)) || !endsCleanly(r)) {
        return false;
    }
    m = decoded;
    return true;
}

// ---- InputRelay ----

size_t encode(const InputRelayMsg& m, std::span<uint8_t> out)
{
    if (m.runCount < 0 || m.runCount > sim::kMaxKarts) {
        return 0;
    }
    uint32_t mask = 0;
    int previousSeat = -1;
    for (int i = 0; i < m.runCount; ++i) {
        const RelayRun& run = m.runs[static_cast<size_t>(i)];
        // Ascending and distinct, so that the mask and the runs in it say the same thing, and the decoder gets them
        // back in the order they were given.
        if (run.seat >= sim::kMaxKarts || run.seat <= previousSeat) {
            return 0;
        }
        if (run.inputs.count < 1 || run.inputs.count > kMaxRelayInputsPerSeat) {
            return 0;
        }
        const int64_t offset = int64_t{run.inputs.firstTick} - int64_t{m.serverTick};
        const uint64_t last = uint64_t{run.inputs.firstTick} + static_cast<uint64_t>(run.inputs.count - 1);
        if (offset < kRelayOffsetMin || offset > kRelayOffsetMax || last > kTickMax) {
            return 0;
        }
        previousSeat = run.seat;
        mask |= 1u << run.seat;
    }

    std::array<uint8_t, kMaxInputRelayBytes> scratch{};
    BitWriter w(scratch);
    w.writeBits(typeByte(MessageType::InputRelay), 8);
    w.writeBits(m.serverTick, 32);
    w.writeBits(mask, 8);
    for (int i = 0; i < m.runCount; ++i) {
        const RelayRun& run = m.runs[static_cast<size_t>(i)];
        w.writeSigned(static_cast<int32_t>(int64_t{run.inputs.firstTick} - int64_t{m.serverTick}), kRelayOffsetBits);
        w.writeBits(static_cast<uint32_t>(run.inputs.count - 1), kRelayCountBits);
        writeCmdSeq(w, std::span<const sim::InputCmd>(run.inputs.cmds).first(static_cast<size_t>(run.inputs.count)));
    }
    const size_t bytes = w.bytesUsed();
    if (w.overflowed() || bytes > out.size()) {
        return 0;
    }
    std::copy_n(scratch.begin(), bytes, out.begin());
    return bytes;
}

bool decode(std::span<const uint8_t> in, InputRelayMsg& m)
{
    if (in.empty() || in[0] != typeByte(MessageType::InputRelay)) {
        return false;
    }
    BitReader r(in.subspan(1));
    const uint32_t serverTick = r.readBits(32);
    const uint32_t mask = r.readBits(8);
    if (r.failed()) {
        return false;
    }
    InputRelayMsg decoded;
    decoded.serverTick = serverTick;
    for (int seat = 0; seat < sim::kMaxKarts; ++seat) {
        if (((mask >> seat) & 1u) == 0) {
            continue;
        }
        const int32_t offset = r.readSigned(kRelayOffsetBits);
        const int count = static_cast<int>(r.readBits(kRelayCountBits)) + 1;
        if (r.failed()) {
            return false;
        }
        const int64_t first = int64_t{serverTick} + offset;
        if (first < 0 || static_cast<uint64_t>(first) + static_cast<uint64_t>(count - 1) > kTickMax) {
            return false;
        }
        RelayRun& run = decoded.runs[static_cast<size_t>(decoded.runCount++)];
        run.seat = static_cast<uint8_t>(seat);
        run.inputs.firstTick = static_cast<sim::Tick>(first);
        run.inputs.count = count;
        if (!readCmdSeq(r, std::span<sim::InputCmd>(run.inputs.cmds).first(static_cast<size_t>(count)))) {
            return false;
        }
    }
    if (!endsCleanly(r)) {
        return false;
    }
    m = decoded;
    return true;
}

// ---- InputSender ----

void InputSender::record(sim::Tick tick, sim::InputCmd cmd)
{
    // A tick the history has already moved 64 past has no slot of its own any more: it would share one with a newer
    // tick.
    if (any_ && tick < newest_ && newest_ - tick >= kHistory) {
        return;
    }
    Slot& slot = slots_[tick % kHistory];
    if (slot.valid && slot.tick == tick) {
        return;
    }
    slot = Slot{tick, canonicalInput(cmd), true};
    if (!any_ || tick > newest_) {
        newest_ = tick;
    }
    any_ = true;
}

void InputSender::ackThrough(sim::Tick tick)
{
    if (!any_) {
        return;
    }
    const sim::Tick clamped = std::min(tick, newest_);
    acked_ = acked_ ? std::max(*acked_, clamped) : clamped;
}

std::optional<sim::InputCmd> InputSender::at(sim::Tick tick) const
{
    if (!any_ || tick > newest_ || newest_ - tick >= kHistory) {
        return std::nullopt;
    }
    const Slot& slot = slots_[tick % kHistory];
    if (!slot.valid || slot.tick != tick) {
        return std::nullopt;
    }
    return slot.cmd;
}

InputRun InputSender::unacked() const
{
    InputRun run;
    if (!any_) {
        return run;
    }
    // Back from the newest, while the ticks are recorded, unacknowledged and consecutive: a hole ends the run, as a run
    // is on consecutive ticks.
    int count = 0;
    sim::Tick tick = newest_;
    while (count < kMaxInputsPerPacket && !(acked_ && tick <= *acked_) && at(tick)) {
        ++count;
        if (tick == 0) {
            break;
        }
        --tick;
    }
    run.count = count;
    run.firstTick = newest_ - static_cast<sim::Tick>(count > 0 ? count - 1 : 0);
    for (int i = 0; i < count; ++i) {
        run.cmds[static_cast<size_t>(i)] = *at(run.firstTick + static_cast<sim::Tick>(i));
    }
    return run;
}

// ---- SeatInputBuffer ----

void SeatInputBuffer::sampleLead(uint64_t newestTick, sim::Tick next)
{
    // Once per tick, from the first run whose newest input is a tick not seen as one before. A run's newest input only
    // moves forward, so "newer than every newest so far" is that test.
    if (lastSampledNewest_ && newestTick <= *lastSampledNewest_) {
        return;
    }
    const int64_t lead = static_cast<int64_t>(newestTick) - int64_t{next};
    // A run far ahead is sampled, but not remembered: a hostile peer could otherwise park the marker at the end of
    // time and stop its own seat's lead from ever being measured again.
    if (lead < kMaxInputLeadTicks && newestTick <= kTickMax) {
        lastSampledNewest_ = static_cast<sim::Tick>(newestTick);
    }
    // -128 is kLeadUnknown, so the range stops at -127; this also keeps the value in an int8_t whatever the ticks are.
    const auto sample = static_cast<int8_t>(std::clamp<int64_t>(lead, -127, 127));
    LeadSample& slot = leadRing_[next % leadRing_.size()];
    if (slot.valid && slot.arrival == next) {
        slot.lead = std::min(slot.lead, sample);
    } else {
        slot = LeadSample{next, sample, true};
    }
}

void SeatInputBuffer::receive(const InputRun& run, sim::Tick nextServerTick)
{
    now_ = std::max(now_, nextServerTick);
    if (run.count < 1) {
        return;
    }
    const int count = std::min(run.count, kMaxInputsPerPacket);
    sampleLead(uint64_t{run.firstTick} + static_cast<uint64_t>(count - 1), nextServerTick);

    for (int i = 0; i < count; ++i) {
        const uint64_t wide = uint64_t{run.firstTick} + static_cast<uint64_t>(i);
        if (wide > kTickMax) {
            ++dropped_; // the tick counter would wrap
            continue;
        }
        const auto tick = static_cast<sim::Tick>(wide);
        const int64_t ahead = int64_t{tick} - int64_t{nextServerTick};
        if (ahead >= kMaxInputLeadTicks || ahead < -kMaxInputLeadTicks) {
            ++dropped_;
            continue;
        }
        Slot& slot = ring_[tick % kRing];
        if (slot.state != SlotState::Empty && slot.tick == tick) {
            continue; // stored or merged already: a redundant copy
        }
        const sim::InputCmd c = canonicalInput(run.cmds[static_cast<size_t>(i)]);
        slot.tick = tick;
        if (ahead >= 0) {
            slot.cmd = c;
            slot.state = SlotState::Stored;
            if (!anyStored_ || tick > newestStored_) {
                newestStored_ = tick;
                anyStored_ = true;
            }
        } else {
            // Late: only its edges can still matter. Its levels are stale, and the repeat rule has stood in for them.
            slot.cmd = sim::InputCmd{};
            slot.state = SlotState::Merged;
            pendingEdges_ = static_cast<uint8_t>(pendingEdges_ | (c.buttons & kEdgeBits));
            if ((c.buttons & sim::kFireReleased) != 0) {
                pendingCharge_ = std::max(pendingCharge_, c.charge);
            }
        }
        newestReceived_ = std::max(newestReceived_, tick);
    }
}

AppliedInput SeatInputBuffer::take(sim::Tick tick)
{
    now_ = std::max(now_, tick);
    AppliedInput applied;
    const Slot& slot = ring_[tick % kRing];
    if (slot.state == SlotState::Stored && slot.tick == tick) {
        applied.cmd = slot.cmd;
    } else {
        applied.cmd = sim::levelsOnly(previous_);
        applied.repeated = true;
    }
    if (pendingEdges_ != 0) {
        applied.cmd.buttons = static_cast<uint8_t>(applied.cmd.buttons | pendingEdges_);
        if ((pendingEdges_ & sim::kFireReleased) != 0) {
            applied.cmd.charge = std::max(applied.cmd.charge, pendingCharge_);
        }
        pendingEdges_ = 0;
        pendingCharge_ = 0;
    }
    previous_ = applied.cmd;
    return applied;
}

int8_t SeatInputBuffer::leadTicks() const
{
    bool any = false;
    int8_t lowest = kLeadUnknown;
    for (const LeadSample& sample : leadRing_) {
        if (!sample.valid || sample.arrival > now_ || now_ - sample.arrival >= kLeadWindowTicks) {
            continue;
        }
        lowest = any ? std::min(lowest, sample.lead) : sample.lead;
        any = true;
    }
    return lowest;
}

InputRun SeatInputBuffer::heldAfter(sim::Tick tick) const
{
    InputRun run;
    run.firstTick = tick + 1;
    while (run.count < kMaxInputsPerPacket) {
        const sim::Tick t = run.firstTick + static_cast<sim::Tick>(run.count);
        const Slot& slot = ring_[t % kRing];
        if (slot.state != SlotState::Stored || slot.tick != t) {
            break;
        }
        run.cmds[static_cast<size_t>(run.count++)] = slot.cmd;
    }
    return run;
}

InputRun SeatInputBuffer::takeNewSinceLastRelay(uint8_t forClient)
{
    InputRun run;
    if (forClient >= sim::kMaxKarts || !anyStored_) {
        return run;
    }
    std::optional<sim::Tick>& through = relayedThrough_[forClient];
    // Back from the newest stored input, over consecutive stored ticks that this client has not been sent.
    int count = 0;
    sim::Tick tick = newestStored_;
    while (count < kMaxRelayInputsPerSeat && !(through && tick <= *through)) {
        const Slot& slot = ring_[tick % kRing];
        if (slot.state != SlotState::Stored || slot.tick != tick) {
            break;
        }
        ++count;
        if (tick == 0) {
            break;
        }
        --tick;
    }
    if (count == 0) {
        return run;
    }
    run.firstTick = newestStored_ - static_cast<sim::Tick>(count - 1);
    for (int i = 0; i < count; ++i) {
        const sim::Tick t = run.firstTick + static_cast<sim::Tick>(i);
        run.cmds[static_cast<size_t>(i)] = ring_[t % kRing].cmd;
    }
    run.count = count;
    through = newestStored_;
    return run;
}

} // namespace kr::net
