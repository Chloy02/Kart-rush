// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The snapshot codec (Task 14, ADR-004 as revised on 2026-11-04): the bit-level format of Snapshot (type 5, a delta
// against a baseline the client acked) and SnapshotPart (type 6, a full snapshot in 2 or 3 parts), the encoders the
// server uses, and the decoder the client uses. Protocol contract items 3, 5, 6, 8, 9 and 10 (Wire.hpp) land here.
//
// Wire format (protocol 2, M3, with protocol 4's u4 kinds; little-endian bit packing after the type byte, see
// BitPacking.hpp). S is the snapshot's tick, and every tick on the wire except S itself is an offset from it, so no
// field holds a full tick but S.
//   delta, type 5: u32 S · u7 S-baseline (even, 2..126) · s8 lead · s8 newest held input - S (-128 = none) ·
//                  u16 echoMs, then inputs, events, match state, karts and entities, each as a delta against the
//                  baseline.
//   part, type 6:  u32 S · u2 part · u2 partCount (2..3). Part 0: s8 lead · s8 newest held input - S · u16 echoMs, then
//                  inputs, events, match state, karts, all in full. Parts 1 and 2: u7 totalEntities · u7 firstIndex ·
//                  u7 count, then that many full entities.
// The section layouts are written out at the top of SnapshotSections.cpp, and pinned bit for bit by
// tests/net/SnapshotLayoutTest.cpp and, for protocol 2's match block and events, tests/net/MatchSectionTest.cpp.
//
// The packet limit is kept by mechanism, never by dropping state (ADR-004, revised):
//   - Every snapshot is a complete world state: the encoder never leaves out a kart, an entity or a field.
//   - Events are written in the order given until the next one would pass the limit; the rest stay due in the outbox
//     (eventsWritten), and the server marks only the written ones as sent.
//   - A delta that passes the limit even with no events (fits == false) is replaced by a full snapshot in parts.
//
// A decoder takes a packet only if it is exactly one message, as Wire.hpp requires: nothing after it but the zero
// padding of its last byte. It is where untrusted bytes become a QuantizedWorld, and dequantize() validates nothing, so
// decode() rejects as Malformed everything dequantize or the sim could not take: an unknown entity kind, a live entity
// out of id order, an even PCG increment, a seat out of range, a position outside the wire's s21 range.
#pragma once

#include "net/model/BitPacking.hpp"
#include "net/model/InputPipeline.hpp"
#include "net/model/Wire.hpp"
#include "net/server/EventOutbox.hpp"
#include "net/transport/Transport.hpp"
#include "sim/Events.hpp"
#include "sim/Quantization.hpp"
#include "sim/SimTypes.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace kr::net {

// "No baseline": a full snapshot's baselineTick, and newestComplete() before the first complete snapshot. No snapshot
// is ever taken at this tick, and the decoder rejects one that says it was.
inline constexpr sim::Tick kNoBaseline = 0xFFFFFFFFu;
// How many decoded snapshots the client keeps as baselines, and how many the server keeps to delta against: 32 at 30
// per second is about one second.
inline constexpr int kBaselineRing = 32;
// A full snapshot is 2 or 3 parts: part 0 and one or two entity parts.
inline constexpr int kMaxSnapshotParts = 3;

struct SnapshotHeader {
    sim::Tick tick = 0;                      // S
    sim::Tick baselineTick = kNoBaseline;    // set by the decoder; the encoder takes the baseline's own tick
    int8_t inputLead = kLeadUnknown;         // contract item 9
    std::optional<sim::Tick> ackedInputTick; // the newest input the server holds for the receiver; in [S-127, S+127]
    uint16_t echoTimeMs = 0;                 // contract item 10
};

// The input section: every occupied seat's input applied at S (the receiver's own entry is its echo), and the inputs
// the server already holds for the ticks after S, for players and bots alike. A seat that is not in occupiedSeats is
// ignored by the encoder and left default by the decoder. The decoder sets an occupied seat's held run to start at S +
// 1 even when it is empty, as SeatInputBuffer::heldAfter does.
struct SnapshotInputs {
    uint8_t occupiedSeats = 0;                                // one bit per seat
    std::array<AppliedInput, sim::kMaxKarts> appliedAtTick{}; // canonical commands (canonicalInput)
    std::array<InputRun, sim::kMaxKarts> held{};              // at most 12 each, starting in S+1 .. S+64
};

struct SnapshotContent {
    SnapshotHeader header;
    sim::QuantizedWorld state; // state.tick == header.tick
    SnapshotInputs inputs;
    // The outbox's due events, in the order given. A SimEvent travels in its canonical form: an entity event carries
    // only the entity id and is rebuilt with seatA = ownerOf(id), seatB = kNoSeat and reserved = 0; EntityHitKart is
    // seatA = victim, seatB = kNoSeat. The encoder asserts the form, and the decoder always produces it.
    std::array<sim::SimEvent, kMaxEventsPerSnapshot> events{};
    int eventCount = 0;
};

struct DeltaEncodeResult {
    bool fits = false; // false: even the delta with zero events (header, inputs, world state) exceeds the limit, so the
                       // caller sends full parts (M1, Minor 1)
    size_t size = 0;
    int eventsWritten = 0; // events past eventsWritten stay due in the outbox
};

// Encodes c as a delta against `baseline` (the snapshot the client acked, whose tick is S minus an even 2..126), into
// out, and keeps it within min(out.size(), kMaxPacketPayload) bytes by writing only the events that fit, in order. When
// fits is false nothing is written and size is 0. c.header.baselineTick is ignored. The ranges the wire holds are the
// caller's contract, asserted in debug builds: positions within s21, suspension within u12, a pair cooldown within u4,
// an event at most 1,023 ticks old, an entity at most 65,535 ticks old, a held run of at most 12 inputs starting in
// S+1 .. S+64, ids made of their owner, spawn tick and slot, and no stray bits in an inactive kart or an empty slot.
[[nodiscard]] DeltaEncodeResult encodeDeltaSnapshot(const SnapshotContent& c, const sim::QuantizedWorld& baseline,
                                                    std::span<uint8_t> out);

struct SnapshotParts {
    std::array<std::array<uint8_t, kMaxPacketPayload>, kMaxSnapshotParts> bytes{};
    std::array<size_t, kMaxSnapshotParts> sizes{};
    int count = 0;
    int eventsWritten = 0; // all in part 0; the rest stay due in the outbox, as for a delta
};

// Encodes c as a full snapshot in 2 or 3 parts of at most kMaxPacketPayload bytes. Part 0 carries everything but the
// entities, and its events are deferred like a delta's. The entities go in id order into part 1, and into part 2 once
// part 1 would pass the limit. Returns false, leaving parts.count 0, only when the world state does not fit: part 0
// without events, or the entities in two parts.
[[nodiscard]] bool encodeFullSnapshot(const SnapshotContent& c, SnapshotParts& parts);

enum class DecodeStatus : uint8_t {
    Complete,        // a whole snapshot was decoded; out holds it, and it is now a baseline
    NeedOtherPart,   // a part of a full snapshot was taken; the others have not all arrived
    MissingBaseline, // a delta against a tick this decoder does not hold
    Malformed,       // not a snapshot this codec writes; nothing was taken
    Stale            // not newer than the newest complete snapshot; nothing was taken
};

// Whether an event is in its wire form, the form the decoder rebuilds (whatever its age), by each kind's own rules:
//   KartBump        seatA and seatB seats, no entity, reserved 0;
//   Entity{Spawned, Despawned, Evicted}: an entity of a seat's, seatA its owner, seatB kNoSeat, reserved 0;
//   EntityHitKart   seatA the victim, an entity of a seat's, seatB kNoSeat, reserved 0;
//   KartWrecked     seatA the victim, seatB the credited seat or kNoSeat, reserved a DamageCause (1-5), no entity;
//   LootPicked      seatA the picker, seatB kNoSeat, reserved a WeaponKind (1-4), entity the box index (0-15).
// The encoder asserts it of every event it writes, and the server puts nothing else into an outbox (B1), so a release
// build never sends an event that a client would rebuild as another.
[[nodiscard]] bool wireFormEvent(const sim::SimEvent& e);

// The client's side. It keeps the last kBaselineRing complete snapshots as baselines and assembles full snapshots from
// their parts, which may arrive in any order. At most two full snapshots are assembled at once; a part of an older tick
// than both is Stale.
class SnapshotDecoder {
  public:
    // Takes one packet of type Snapshot or SnapshotPart. out is written only when the result is Complete. Every read is
    // bounds-checked and every count is range-checked: any bytes give one of the five results, never a crash.
    DecodeStatus decode(std::span<const uint8_t> packet, SnapshotContent& out);

    // The tick of the newest complete snapshot, which is the client's snapshot ack; kNoBaseline before the first.
    [[nodiscard]] sim::Tick newestComplete() const { return newest_; }

  private:
    struct Stored {
        sim::QuantizedWorld world;
        bool valid = false;
    };
    // A full snapshot being put together. The entities of parts 1 and 2 are placed by their own indices.
    struct Assembly {
        bool active = false;
        sim::Tick tick = 0;
        uint8_t partCount = 0;
        uint8_t received = 0;   // bit p: part p has been taken
        int totalEntities = -1; // from the first entity part, -1 until then
        uint64_t filled = 0;    // bit i: entity i has been placed
        SnapshotContent content;
    };
    static constexpr size_t kAssemblySlots = 2;

    DecodeStatus decodeDelta(BitReader& r, SnapshotContent& out);
    DecodeStatus decodePart(BitReader& r, SnapshotContent& out);
    [[nodiscard]] const sim::QuantizedWorld* findBaseline(sim::Tick tick) const;
    [[nodiscard]] bool isStale(sim::Tick tick) const { return newest_ != kNoBaseline && tick <= newest_; }
    [[nodiscard]] Assembly* assemblyFor(sim::Tick tick);
    void complete(const SnapshotContent& c);

    std::array<Stored, kBaselineRing> ring_{};
    size_t ringNext_ = 0;
    sim::Tick newest_ = kNoBaseline;
    std::array<Assembly, kAssemblySlots> assemblies_{};
};

// What the source files of the codec share: the bit sink with its exact bit count, and the per-section codecs.
// Internal: nothing outside SnapshotCodec.cpp, SnapshotSections.cpp and SnapshotMatchSections.cpp calls these.
namespace detail {

// A BitWriter that also counts the bits it was given, exactly (BitWriter itself reports whole bytes), or, with no
// buffer, only counts. The encoders run each section twice: once to count, so that the events that fit can be chosen
// before anything is written (BitWriter's overflow is sticky and all-or-nothing, so "write and check" cannot choose),
// and once to write.
class BitSink {
  public:
    BitSink() : writer_(std::span<uint8_t>{}), countOnly_(true) {}
    explicit BitSink(std::span<uint8_t> buffer) : writer_(buffer) {}

    void bits(uint32_t value, int count);
    void sbits(int32_t value, int count);
    void flag(bool b) { bits(b ? 1u : 0u, 1); }
    // writeInputCmd and writeCmdSeq, with the bits they write counted from their documented format (a command is 19
    // bits, 27 with a release; a run's later commands are one bit when equal to the one before).
    void cmd(sim::InputCmd c);
    void cmdSeq(std::span<const sim::InputCmd> cmds);

    [[nodiscard]] size_t bitCount() const { return bits_; }
    [[nodiscard]] bool overflowed() const { return !countOnly_ && writer_.overflowed(); }
    [[nodiscard]] size_t bytesUsed() const { return (bits_ + 7) / 8; }
    // Whether the counted bits and the writer's own byte count agree: a check on the counting, for debug builds.
    [[nodiscard]] bool countAgrees() const
    {
        return countOnly_ || writer_.overflowed() || writer_.bytesUsed() == bytesUsed();
    }

  private:
    BitWriter writer_;
    bool countOnly_ = false;
    size_t bits_ = 0;
};

// Encoders. The delta ones take the baseline; with a null baseline they write the full form. `now` is S.
void writeInputs(BitSink& s, const SnapshotInputs& in, sim::Tick now);
[[nodiscard]] size_t eventBits(const sim::SimEvent& e);
void writeEvents(BitSink& s, std::span<const sim::SimEvent> events, sim::Tick now);
// The match state's S is cur.tick, and the decoder's is out.tick, which the caller sets to S before reading.
void writeMatchState(BitSink& s, const sim::QuantizedWorld& cur, const sim::QuantizedWorld* baseline);
void writeKarts(BitSink& s, const sim::QuantizedWorld& cur, const sim::QuantizedWorld* baseline, sim::Tick now);
void writeEntitiesDelta(BitSink& s, const sim::QuantizedWorld& cur, const sim::QuantizedWorld& baseline, sim::Tick now);
[[nodiscard]] size_t fullEntityBits(const sim::QuantizedEntity& e);
void writeFullEntity(BitSink& s, const sim::QuantizedEntity& e, sim::Tick now);

// Decoders. They return false for anything the encoders would not have written, and when the reader ran out. Where one
// reads into a world, a false return leaves that world unspecified.
[[nodiscard]] bool readInputs(BitReader& r, sim::Tick now, SnapshotInputs& out);
[[nodiscard]] bool readEvents(BitReader& r, sim::Tick now, SnapshotContent& out);
[[nodiscard]] bool readMatchState(BitReader& r, const sim::QuantizedWorld* baseline, sim::QuantizedWorld& out);
[[nodiscard]] bool readKarts(BitReader& r, const sim::QuantizedWorld* baseline, sim::Tick now,
                             sim::QuantizedWorld& out);
[[nodiscard]] bool readEntitiesDelta(BitReader& r, sim::Tick now, const sim::QuantizedWorld& baseline,
                                     sim::QuantizedWorld& out);
[[nodiscard]] bool readFullEntity(BitReader& r, sim::Tick now, sim::QuantizedEntity& out);

// What dequantize relies on and validates nothing of: entityCount within the table, every live entity of a known kind
// with its owner in range, in strictly ascending id order, every slot beyond the count and every inactive kart
// all-zero, a kart's lastAttacker in -1..7, an odd PCG increment, and every seat's respawn point one of the 8 spawns.
[[nodiscard]] bool validWorld(const sim::QuantizedWorld& w);

} // namespace detail

} // namespace kr::net
