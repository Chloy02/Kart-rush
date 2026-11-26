// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Snapshot packets: the headers, the packet limit (which events fit, when a delta falls back to full parts, how the
// entities split across parts), and the decoder with its baselines and part assembly. The sections are in
// SnapshotSections.cpp, and the format is described in SnapshotCodec.hpp.
#include "net/model/SnapshotCodec.hpp"

#include "net/transport/Transport.hpp"
#include "sim/Simulation.hpp"
#include "sim/world/EntityState.hpp"

#include <algorithm>
#include <cassert>
#include <initializer_list>
#include <limits>
#include <optional>
#include <utility>

namespace kr::net {

using sim::EntityId;
using sim::EventKind;
using sim::QuantizedWorld;
using sim::SimEvent;
using sim::Tick;

namespace {

constexpr size_t kLimitBits = kMaxPacketPayload * 8;
constexpr int kNoneOffset = -128;       // "newest held input - S" for no input held
constexpr uint32_t kMinBaselineAge = 2; // snapshots are on even ticks, so the offset is even
constexpr uint32_t kMaxBaselineAge = 126;
constexpr uint32_t kEntityPartHeaderBits = 21;     // u7 total, u7 first, u7 count
constexpr size_t kPartHeaderBits = 8 + 32 + 2 + 2; // type, S, part, partCount
constexpr size_t kCmdBits = 19;                    // s8 steer, s8 throttle, u3 buttons
constexpr size_t kCmdReleaseBits = 8;              // the charge, only with kFireReleased
// Used by the encoders' asserts, which a release build does not compile.
[[maybe_unused]] constexpr uint32_t kMaxHeldAhead = 64; // u6 firstHeld-S-1 reaches S+1 .. S+64
[[maybe_unused]] constexpr uint32_t kMaxEventAge = 1023;
static_assert(kMaxEventsPerSnapshot <= 63, "the event count is a u6");
static_assert(kMaxEventAge == static_cast<uint32_t>(kMaxEventAgeTicks), "the outbox drops what the wire cannot age");

[[nodiscard]] constexpr uint32_t typeByte(MessageType t)
{
    return static_cast<uint32_t>(t);
}

[[nodiscard]] size_t cmdBits(sim::InputCmd c)
{
    return kCmdBits + ((canonicalInput(c).buttons & sim::kFireReleased) != 0 ? kCmdReleaseBits : 0);
}

// The wire's "newest held input - S". A tick outside [-127, 127] is a caller bug, asserted; a release build sends
// "none" rather than a value that means something else.
[[nodiscard]] int ackOffset(const SnapshotHeader& h, Tick s)
{
    if (!h.ackedInputTick) {
        return kNoneOffset;
    }
    const int64_t d = int64_t{*h.ackedInputTick} - int64_t{s};
    assert(d >= -127 && d <= 127 && "send none when the newest input is 0 or below S-127 (Task 20)");
    return d >= -127 && d <= 127 ? static_cast<int>(d) : kNoneOffset;
}

// The inverse: false when the tick would be below 0 or above the largest tick, which no snapshot can name.
[[nodiscard]] bool ackTick(int32_t offset, Tick s, std::optional<Tick>& out)
{
    if (offset == kNoneOffset) {
        out.reset();
        return true;
    }
    const int64_t t = int64_t{s} + offset;
    if (t < 0 || t >= int64_t{kNoBaseline}) {
        return false;
    }
    out = static_cast<Tick>(t);
    return true;
}

// Whether the reader is at the end of a message: all that is left is under a byte, and it is zero padding. A packet
// longer than its message, or with a stray bit in the padding, is not that message (as in InputPipeline.cpp).
[[nodiscard]] bool endsCleanly(BitReader& r)
{
    const size_t left = r.bitsRemaining();
    if (r.failed() || left >= 8) {
        return false;
    }
    return left == 0 || (r.readBits(static_cast<int>(left)) == 0 && !r.failed());
}

// The fixed part of every snapshot's header after S: lead, newest held input, echo.
void writeLeadAckEcho(detail::BitSink& s, const SnapshotHeader& h)
{
    s.sbits(h.inputLead, 8);
    s.sbits(ackOffset(h, h.tick), 8);
    s.bits(h.echoTimeMs, 16);
}

[[nodiscard]] bool readLeadAckEcho(BitReader& r, Tick tick, SnapshotHeader& h)
{
    h.tick = tick;
    h.inputLead = static_cast<int8_t>(r.readSigned(8));
    const int32_t ack = r.readSigned(8);
    h.echoTimeMs = static_cast<uint16_t>(r.readBits(16));
    return !r.failed() && ackTick(ack, tick, h.ackedInputTick);
}

// ---- events (their wire form) ----

constexpr size_t kEventHeaderBits = 3 + 10;
constexpr size_t kEntityIdBits = 3 + 16 + 8;

void writeEntityId(detail::BitSink& s, uint32_t id)
{
    assert((id >> 24) < sim::kMaxKarts && "an entity's owner is a seat");
    s.bits(id >> 24, 3);
    s.bits((id >> 8) & 0xFFFFu, 16);
    s.bits(id & 0xFFu, 8);
}

[[nodiscard]] uint32_t readEntityId(BitReader& r)
{
    const auto owner = static_cast<uint8_t>(r.readBits(3));
    const uint32_t tickLow = r.readBits(16);
    const auto slot = static_cast<uint8_t>(r.readBits(8));
    return sim::makeEntityId(owner, tickLow, slot).value;
}

// The form a SimEvent has on the wire and after it: what the decoder rebuilds from what it reads.
[[maybe_unused]] [[nodiscard]] bool canonicalEvent(const SimEvent& e, Tick now)
{
    if (e.tick > now || now - e.tick > kMaxEventAge || e.reserved != 0) {
        return false;
    }
    switch (e.kind) {
    case EventKind::KartBump:
        return e.seatA < sim::kMaxKarts && e.seatB < sim::kMaxKarts && e.entity == 0;
    case EventKind::EntitySpawned:
    case EventKind::EntityDespawned:
    case EventKind::EntityEvicted:
        return (e.entity >> 24) < sim::kMaxKarts && e.seatA == sim::ownerOf(EntityId{e.entity}) &&
               e.seatB == sim::kNoSeat;
    case EventKind::EntityHitKart:
        return e.seatA < sim::kMaxKarts && (e.entity >> 24) < sim::kMaxKarts && e.seatB == sim::kNoSeat;
    case EventKind::KartWrecked: // M3: protocol 2 carries them (M3 Task 2); until then they are not wire events
    case EventKind::LootPicked:
        return false;
    }
    return false;
}

// ---- the delta ----

void writeDelta(detail::BitSink& s, const SnapshotContent& c, const QuantizedWorld& baseline, uint32_t age,
                std::span<const SimEvent> events)
{
    const Tick now = c.header.tick;
    s.bits(typeByte(MessageType::Snapshot), 8);
    s.bits(now, 32);
    s.bits(age, 7);
    writeLeadAckEcho(s, c.header);
    detail::writeInputs(s, c.inputs, now);
    detail::writeEvents(s, events, now);
    detail::writeMatchState(s, c.state, &baseline);
    detail::writeKarts(s, c.state, &baseline, now);
    detail::writeEntitiesDelta(s, c.state, baseline, now);
}

// ---- the parts ----

void writePart0(detail::BitSink& s, const SnapshotContent& c, int partCount, std::span<const SimEvent> events)
{
    const Tick now = c.header.tick;
    s.bits(typeByte(MessageType::SnapshotPart), 8);
    s.bits(now, 32);
    s.bits(0, 2);
    s.bits(static_cast<uint32_t>(partCount), 2);
    writeLeadAckEcho(s, c.header);
    detail::writeInputs(s, c.inputs, now);
    detail::writeEvents(s, events, now);
    detail::writeMatchState(s, c.state, nullptr);
    detail::writeKarts(s, c.state, nullptr, now);
}

void writeEntityPart(detail::BitSink& s, const SnapshotContent& c, int part, int partCount, size_t first, size_t count)
{
    const Tick now = c.header.tick;
    s.bits(typeByte(MessageType::SnapshotPart), 8);
    s.bits(now, 32);
    s.bits(static_cast<uint32_t>(part), 2);
    s.bits(static_cast<uint32_t>(partCount), 2);
    s.bits(c.state.entityCount, 7);
    s.bits(static_cast<uint32_t>(first), 7);
    s.bits(static_cast<uint32_t>(count), 7);
    for (size_t i = first; i < first + count; ++i) {
        detail::writeFullEntity(s, c.state.entities[i], now);
    }
}

// How many of `events` fit after `fixedBits` of everything else, in order and as many as the limit allows: the first
// that would push the packet past it, and all after it, stay due.
[[nodiscard]] int eventsThatFit(std::span<const SimEvent> events, size_t fixedBits, size_t limitBits)
{
    size_t bits = fixedBits;
    int n = 0;
    for (const SimEvent& e : events) {
        bits += detail::eventBits(e);
        if (bits > limitBits) {
            break;
        }
        ++n;
    }
    return n;
}

[[nodiscard]] std::span<const SimEvent> dueEvents(const SnapshotContent& c)
{
    assert(c.eventCount >= 0 && c.eventCount <= kMaxEventsPerSnapshot);
    const auto n = static_cast<size_t>(std::clamp(c.eventCount, 0, kMaxEventsPerSnapshot));
    return std::span<const SimEvent>(c.events).first(n);
}

// What a part carries of the entities, in id order: part 1 takes as many as fit, and part 2 the rest. False when two
// entity parts cannot hold them all.
struct EntitySplit {
    size_t inFirst = 0, inSecond = 0;
};

[[nodiscard]] bool splitEntities(const SnapshotContent& c, EntitySplit& split)
{
    size_t i = 0;
    const size_t count = std::min<size_t>(c.state.entityCount, sim::kMaxEntities);
    for (size_t* into : {&split.inFirst, &split.inSecond}) {
        size_t bits = kPartHeaderBits + kEntityPartHeaderBits;
        while (i < count && bits + detail::fullEntityBits(c.state.entities[i]) <= kLimitBits) {
            bits += detail::fullEntityBits(c.state.entities[i]);
            ++i;
            ++*into;
        }
    }
    return i == count;
}

// The new ring slot for a decoded snapshot, and the part of a state that parts 1 and 2 do not carry.
void copyPartZero(const SnapshotContent& from, SnapshotContent& to)
{
    to.header = from.header;
    to.inputs = from.inputs;
    to.events = from.events;
    to.eventCount = from.eventCount;
    // Everything of the state but the entities and their count, which parts 1 and 2 place themselves.
    to.state.tick = from.state.tick;
    to.state.rngState = from.state.rngState;
    to.state.rngInc = from.state.rngInc;
    to.state.karts = from.state.karts;
    to.state.pairCooldown = from.state.pairCooldown;
}

[[nodiscard]] bool readPartZero(BitReader& r, Tick tick, SnapshotContent& c)
{
    c.header.baselineTick = kNoBaseline;
    c.state.tick = tick;
    return readLeadAckEcho(r, tick, c.header) && detail::readInputs(r, tick, c.inputs) &&
           detail::readEvents(r, tick, c) && detail::readMatchState(r, nullptr, c.state) &&
           detail::readKarts(r, nullptr, tick, c.state) && endsCleanly(r);
}

struct EntityPart {
    uint32_t total = 0, first = 0, count = 0;
    std::array<sim::QuantizedEntity, sim::kMaxEntities> entities{};
};

[[nodiscard]] bool readEntityPart(BitReader& r, Tick tick, EntityPart& p)
{
    p.total = r.readBits(7);
    p.first = r.readBits(7);
    p.count = r.readBits(7);
    if (r.failed() || p.total > sim::kMaxEntities || p.first + p.count > p.total) {
        return false;
    }
    for (uint32_t i = 0; i < p.count; ++i) {
        if (!detail::readFullEntity(r, tick, p.entities[i])) {
            return false;
        }
    }
    return endsCleanly(r);
}

// The bits first .. first + count - 1.
[[nodiscard]] uint64_t rangeMask(uint32_t first, uint32_t count)
{
    if (count == 0) {
        return 0; // and first may be 64 here, which is no shift to make
    }
    return count == 64 ? ~uint64_t{0} : ((uint64_t{1} << count) - 1) << first;
}

} // namespace

namespace detail {

void BitSink::bits(uint32_t value, int count)
{
    bits_ += static_cast<size_t>(count);
    if (!countOnly_) {
        writer_.writeBits(value, count);
    }
}

void BitSink::sbits(int32_t value, int count)
{
    bits_ += static_cast<size_t>(count);
    if (!countOnly_) {
        writer_.writeSigned(value, count);
    }
}

void BitSink::cmd(sim::InputCmd c)
{
    bits_ += cmdBits(c);
    if (!countOnly_) {
        writeInputCmd(writer_, c);
    }
}

void BitSink::cmdSeq(std::span<const sim::InputCmd> cmds)
{
    for (size_t i = 0; i < cmds.size(); ++i) {
        // The first in full; each next as one bit when equal to the one before (compared canonically), else in full.
        const bool same = i > 0 && canonicalInput(cmds[i]) == canonicalInput(cmds[i - 1]);
        bits_ += (i > 0 ? 1 : 0) + (same ? 0 : cmdBits(cmds[i]));
    }
    if (!countOnly_) {
        writeCmdSeq(writer_, cmds);
    }
}

// ---- inputs ----

void writeInputs(BitSink& s, const SnapshotInputs& in, Tick now)
{
    s.bits(in.occupiedSeats, 8);
    for (size_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        if ((in.occupiedSeats & (1u << seat)) == 0) {
            continue;
        }
        const AppliedInput& applied = in.appliedAtTick[seat];
        const InputRun& held = in.held[seat];
        assert(held.count >= 0 && held.count <= kMaxInputsPerPacket);
        const int count = std::clamp(held.count, 0, kMaxInputsPerPacket);
        s.cmd(applied.cmd);
        s.flag(applied.repeated);
        s.bits(static_cast<uint32_t>(count), 4);
        if (count > 0) {
            assert(held.firstTick > now && held.firstTick - now <= kMaxHeldAhead && "held inputs start in S+1 .. S+64");
            s.bits(held.firstTick - now - 1, 6);
            s.cmdSeq(std::span<const sim::InputCmd>(held.cmds).first(static_cast<size_t>(count)));
        }
    }
}

bool readInputs(BitReader& r, Tick now, SnapshotInputs& out)
{
    out = SnapshotInputs{};
    out.occupiedSeats = static_cast<uint8_t>(r.readBits(8));
    for (size_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        if ((out.occupiedSeats & (1u << seat)) == 0) {
            continue;
        }
        AppliedInput& applied = out.appliedAtTick[seat];
        InputRun& held = out.held[seat];
        applied.cmd = readInputCmd(r);
        applied.repeated = r.readBool();
        const uint32_t count = r.readBits(4);
        if (r.failed() || count > static_cast<uint32_t>(kMaxInputsPerPacket)) {
            return false;
        }
        held.firstTick = now + 1; // as SeatInputBuffer::heldAfter, an empty run starts right after S
        if (count > 0) {
            const uint64_t first = uint64_t{now} + 1 + r.readBits(6);
            if (first + count - 1 > std::numeric_limits<Tick>::max()) {
                return false;
            }
            held.firstTick = static_cast<Tick>(first);
            held.count = static_cast<int>(count);
            if (!readCmdSeq(r, std::span<sim::InputCmd>(held.cmds).first(count))) {
                return false;
            }
        }
    }
    return !r.failed();
}

// ---- events ----

size_t eventBits(const SimEvent& e)
{
    switch (e.kind) {
    case EventKind::KartBump:
        return kEventHeaderBits + 3 + 3;
    case EventKind::EntitySpawned:
    case EventKind::EntityDespawned:
    case EventKind::EntityEvicted:
        return kEventHeaderBits + kEntityIdBits;
    case EventKind::EntityHitKart:
        return kEventHeaderBits + 3 + kEntityIdBits;
    case EventKind::KartWrecked: // M3 Task 2
    case EventKind::LootPicked:
        break;
    }
    return kEventHeaderBits; // not an event: the encoder asserts, and the decoder rejects the kind
}

void writeEvents(BitSink& s, std::span<const SimEvent> events, Tick now)
{
    assert(events.size() <= static_cast<size_t>(kMaxEventsPerSnapshot));
    s.bits(static_cast<uint32_t>(events.size()), 6);
    for (const SimEvent& e : events) {
        assert(canonicalEvent(e, now) && "an event travels as its kind, age and ids only");
        s.bits(static_cast<uint32_t>(e.kind), 3);
        s.bits(now - e.tick, 10);
        switch (e.kind) {
        case EventKind::KartBump:
            s.bits(e.seatA, 3);
            s.bits(e.seatB, 3);
            break;
        case EventKind::EntitySpawned:
        case EventKind::EntityDespawned:
        case EventKind::EntityEvicted:
            writeEntityId(s, e.entity);
            break;
        case EventKind::EntityHitKart:
            s.bits(e.seatA, 3);
            writeEntityId(s, e.entity);
            break;
        case EventKind::KartWrecked: // M3 Task 2; canonicalEvent keeps them out until then
        case EventKind::LootPicked:
            break;
        }
    }
}

bool readEvents(BitReader& r, Tick now, SnapshotContent& out)
{
    const uint32_t count = r.readBits(6);
    if (r.failed() || count > static_cast<uint32_t>(kMaxEventsPerSnapshot)) {
        return false;
    }
    out.eventCount = static_cast<int>(count);
    for (uint32_t i = 0; i < count; ++i) {
        SimEvent e;
        const uint32_t kind = r.readBits(3);
        const uint32_t age = r.readBits(10);
        if (r.failed() || age > now) {
            return false;
        }
        e.tick = now - age;
        e.kind = static_cast<EventKind>(kind);
        switch (e.kind) {
        case EventKind::KartBump:
            e.seatA = static_cast<uint8_t>(r.readBits(3));
            e.seatB = static_cast<uint8_t>(r.readBits(3));
            break;
        case EventKind::EntitySpawned:
        case EventKind::EntityDespawned:
        case EventKind::EntityEvicted:
            // The wire says the entity and nothing else: the owner is the id's own, and there is no second seat.
            e.entity = readEntityId(r);
            e.seatA = sim::ownerOf(EntityId{e.entity});
            break;
        case EventKind::EntityHitKart:
            e.seatA = static_cast<uint8_t>(r.readBits(3));
            e.entity = readEntityId(r);
            break;
        default:
            return false;
        }
        out.events[i] = e;
    }
    return !r.failed();
}

} // namespace detail

// ---- encoders ----

DeltaEncodeResult encodeDeltaSnapshot(const SnapshotContent& c, const QuantizedWorld& baseline, std::span<uint8_t> out)
{
    const Tick now = c.header.tick;
    assert(c.state.tick == now && "the state is the snapshot's own tick");
    assert(now != kNoBaseline);
    const uint64_t age = uint64_t{now} - uint64_t{baseline.tick};
    const bool ageOk =
        baseline.tick < now && age >= kMinBaselineAge && age <= kMaxBaselineAge && age % sim::kQuantizeEveryTicks == 0;
    assert(ageOk && "a baseline is an even 2..126 ticks before S");
    if (!ageOk) {
        return {};
    }
    const auto events = dueEvents(c);

    // First count the delta with no events: that is what decides "fits", and what the events have to fit around.
    const size_t limitBits = std::min(out.size(), kMaxPacketPayload) * 8;
    detail::BitSink counter;
    writeDelta(counter, c, baseline, static_cast<uint32_t>(age), events.first(0));
    if (counter.bitCount() > limitBits) {
        return {};
    }
    const int written = eventsThatFit(events, counter.bitCount(), limitBits);

    detail::BitSink sink(out.first(limitBits / 8));
    writeDelta(sink, c, baseline, static_cast<uint32_t>(age), events.first(static_cast<size_t>(written)));
    assert(sink.countAgrees() && sink.bitCount() <= limitBits);
    if (sink.overflowed()) {
        return {};
    }
    return {true, sink.bytesUsed(), written};
}

bool encodeFullSnapshot(const SnapshotContent& c, SnapshotParts& parts)
{
    parts.count = 0;
    parts.sizes = {};
    parts.eventsWritten = 0;
    assert(c.state.tick == c.header.tick && "the state is the snapshot's own tick");
    assert(c.header.tick != kNoBaseline && c.state.entityCount <= sim::kMaxEntities);
    if (c.state.entityCount > sim::kMaxEntities) {
        return false;
    }
    EntitySplit split;
    if (!splitEntities(c, split)) {
        return false;
    }
    const int partCount = split.inSecond > 0 ? 3 : 2;
    const auto events = dueEvents(c);

    detail::BitSink counter;
    writePart0(counter, c, partCount, events.first(0));
    if (counter.bitCount() > kLimitBits) {
        return false;
    }
    const int written = eventsThatFit(events, counter.bitCount(), kLimitBits);

    const std::array<std::pair<size_t, size_t>, 2> ranges{{{0, split.inFirst}, {split.inFirst, split.inSecond}}};
    for (int p = 0; p < partCount; ++p) {
        const auto index = static_cast<size_t>(p);
        detail::BitSink sink{std::span<uint8_t>(parts.bytes[index])};
        if (p == 0) {
            writePart0(sink, c, partCount, events.first(static_cast<size_t>(written)));
        } else {
            writeEntityPart(sink, c, p, partCount, ranges[index - 1].first, ranges[index - 1].second);
        }
        assert(sink.countAgrees());
        if (sink.overflowed()) {
            parts.count = 0;
            parts.sizes = {};
            return false;
        }
        parts.sizes[index] = sink.bytesUsed();
    }
    parts.count = partCount;
    parts.eventsWritten = written;
    return true;
}

// ---- the decoder ----

DecodeStatus SnapshotDecoder::decode(std::span<const uint8_t> packet, SnapshotContent& out)
{
    BitReader r(packet);
    const uint32_t type = r.readBits(8);
    if (r.failed()) {
        return DecodeStatus::Malformed;
    }
    if (type == typeByte(MessageType::Snapshot)) {
        return decodeDelta(r, out);
    }
    if (type == typeByte(MessageType::SnapshotPart)) {
        return decodePart(r, out);
    }
    return DecodeStatus::Malformed;
}

const QuantizedWorld* SnapshotDecoder::findBaseline(Tick tick) const
{
    for (const Stored& s : ring_) {
        if (s.valid && s.world.tick == tick) {
            return &s.world;
        }
    }
    return nullptr;
}

// A complete snapshot becomes a baseline. Parts still being assembled for it or an older tick are moot, and are found
// out by isStale() when their slot is wanted.
void SnapshotDecoder::complete(const SnapshotContent& c)
{
    ring_[ringNext_] = Stored{c.state, true};
    ringNext_ = (ringNext_ + 1) % ring_.size();
    newest_ = c.header.tick;
}

SnapshotDecoder::Assembly* SnapshotDecoder::assemblyFor(Tick tick)
{
    for (Assembly& a : assemblies_) {
        if (a.active && a.tick == tick) {
            return &a;
        }
    }
    // A free slot, or else the one with the oldest tick, unless this tick is older still. A slot that a newer complete
    // snapshot has overtaken is always the oldest, as every tick still wanted is newer than the newest complete one.
    Assembly* slot = nullptr;
    for (Assembly& a : assemblies_) {
        if (!a.active) {
            slot = &a;
            break;
        }
    }
    if (slot == nullptr) {
        slot = &*std::min_element(assemblies_.begin(), assemblies_.end(),
                                  [](const Assembly& a, const Assembly& b) { return a.tick < b.tick; });
        if (tick < slot->tick) {
            return nullptr;
        }
    }
    *slot = Assembly{};
    slot->active = true;
    slot->tick = tick;
    return slot;
}

DecodeStatus SnapshotDecoder::decodeDelta(BitReader& r, SnapshotContent& out)
{
    const Tick tick = r.readBits(32);
    const uint32_t age = r.readBits(7);
    SnapshotHeader h;
    if (r.failed() || tick == kNoBaseline || age < kMinBaselineAge || age > kMaxBaselineAge ||
        age % sim::kQuantizeEveryTicks != 0 || age > tick || !readLeadAckEcho(r, tick, h)) {
        return DecodeStatus::Malformed;
    }
    if (isStale(tick)) {
        return DecodeStatus::Stale;
    }
    const QuantizedWorld* baseline = findBaseline(tick - age);
    if (baseline == nullptr) {
        return DecodeStatus::MissingBaseline;
    }

    // The world starts as the baseline and takes what the stream changes. Nothing reaches `out` unless all of it is
    // good.
    SnapshotContent c;
    c.header = h;
    c.header.baselineTick = tick - age;
    c.state = *baseline;
    c.state.tick = tick;
    if (!detail::readInputs(r, tick, c.inputs) || !detail::readEvents(r, tick, c) ||
        !detail::readMatchState(r, baseline, c.state) || !detail::readKarts(r, baseline, tick, c.state) ||
        !detail::readEntitiesDelta(r, tick, *baseline, c.state) || !endsCleanly(r) || !detail::validWorld(c.state)) {
        return DecodeStatus::Malformed;
    }
    out = c;
    complete(c);
    return DecodeStatus::Complete;
}

DecodeStatus SnapshotDecoder::decodePart(BitReader& r, SnapshotContent& out)
{
    const Tick tick = r.readBits(32);
    const uint32_t part = r.readBits(2);
    const uint32_t partCount = r.readBits(2);
    if (r.failed() || tick == kNoBaseline || partCount < 2 || partCount > kMaxSnapshotParts || part >= partCount) {
        return DecodeStatus::Malformed;
    }
    if (isStale(tick)) {
        return DecodeStatus::Stale;
    }

    // The part is read into its own storage first, so that a bad one changes nothing of the assembly in progress.
    SnapshotContent zero;
    EntityPart entities;
    if (part == 0 ? !readPartZero(r, tick, zero) : !readEntityPart(r, tick, entities)) {
        return DecodeStatus::Malformed;
    }
    Assembly* a = assemblyFor(tick);
    if (a == nullptr) {
        return DecodeStatus::Stale; // older than both full snapshots being assembled
    }
    const auto abandon = [&] {
        *a = Assembly{};
        return DecodeStatus::Malformed;
    };
    if (a->partCount == 0) {
        a->partCount = static_cast<uint8_t>(partCount);
    } else if (a->partCount != partCount) {
        return abandon();
    }
    if ((a->received & (1u << part)) != 0) {
        return DecodeStatus::NeedOtherPart; // a duplicate of a part already taken
    }

    if (part == 0) {
        copyPartZero(zero, a->content);
    } else {
        const uint64_t mask = rangeMask(entities.first, entities.count);
        if ((a->totalEntities >= 0 && a->totalEntities != static_cast<int>(entities.total)) ||
            (a->filled & mask) != 0) {
            return abandon(); // the parts disagree about the entities
        }
        a->totalEntities = static_cast<int>(entities.total);
        a->filled |= mask;
        std::copy_n(entities.entities.begin(), entities.count, a->content.state.entities.begin() + entities.first);
    }
    a->received = static_cast<uint8_t>(a->received | (1u << part));
    if (a->received != (1u << partCount) - 1) {
        return DecodeStatus::NeedOtherPart;
    }

    // Every part is here: the entities must be exactly the list the parts say, and the world as good as a delta's.
    const auto total = static_cast<uint32_t>(a->totalEntities);
    if (a->filled != rangeMask(0, total)) {
        return abandon();
    }
    a->content.state.entityCount = total;
    if (!detail::validWorld(a->content.state)) {
        return abandon();
    }
    out = a->content;
    complete(out);
    *a = Assembly{};
    return DecodeStatus::Complete;
}

} // namespace kr::net
