// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The tick-tagged input pipeline (Task 7, ADR-004): the bit-level formats of InputUp and InputRelay, the client's
// input history with its resend window, and the server's per-seat input buffer. Protocol contract items 4, 5, 7 and 9
// (Wire.hpp) are implemented here and in Tasks 20 and 21.
//
// Every input on the wire, in a history or in a buffer is in canonical form (canonicalInput), so the server's echo of
// an input always equals the entry in the client's own history, and two peers that agree on a tick's input agree on
// its bytes.
//
// Wire formats (protocol 1, little-endian bit packing after the type byte; see BitPacking.hpp):
//   InputUp,    type 4: u32 newestTick · u4 count (1-12) · u8 ackAge · u16 timeMs · cmdSeq(count), oldest first.
//               ackAge = newestTick - ackedSnapshot, and 255 means no ack (none, or 255 ticks or more behind).
//               At most 51 B (403 bits); 12 repeats of one input without a release are 13 B.
//   InputRelay, type 7: u32 S · u8 seatMask; then, for each seat in the mask, ascending:
//               s8 (firstTick - S) · u2 (count - 1) · cmdSeq(count). An empty relay is 6 B; 7 seats of 4 inputs, every
//               one with a release, are 112 B.
//   cmdSeq: the first command in full, then for each next one a bit "same as the previous" or the command in full.
//   command: s8 steer · s8 throttle · u3 buttons, then u8 charge only when the buttons include kFireReleased.
// A decoder takes a packet only if it is exactly one message: nothing after it but the zero padding of its last byte,
// so trailing bytes, and a stray padding bit, are errors. (A command equal to its predecessor may be written in full
// instead of as the "same" bit; both decode.)
#pragma once

#include "net/model/BitPacking.hpp"
#include "net/model/Wire.hpp"
#include "sim/SimTypes.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace kr::net {

inline constexpr int kMaxInputsPerPacket = 12; // ADR-004: all unacknowledged inputs, at most 12
inline constexpr int kMaxInputLeadTicks = 64;  // inputs further ahead than the history are dropped
inline constexpr int kMaxRelayInputsPerSeat = 4;

// The largest an InputUp can be, which is ADR-004's budget check (the budget is 55 B), and the largest an InputRelay
// can be (8 runs; the server sends at most 7, as a client's own seat is never relayed to it).
inline constexpr size_t kMaxInputUpBytes = 51;
inline constexpr size_t kInputUpBudgetBytes = 55;
inline constexpr size_t kMaxInputRelayBytes = 127;

// The command's form on the wire and in every history: steer and throttle in [-127, 127] (-128 is a bit pattern a
// hostile peer can write, and negating it would overflow), buttons limited to the three defined bits, and a charge
// only with kFireReleased (an edge's data means nothing without its edge; m21).
[[nodiscard]] sim::InputCmd canonicalInput(sim::InputCmd c);

// A canonical command: s8 steer, s8 throttle, u3 buttons, then u8 charge only with kFireReleased. The writer
// canonicalises first, so it never emits a command the reader would change. The reader reads a steer or throttle of
// -128 as -127. Both set the stream's failure flag, as always, on a stream that is too short.
void writeInputCmd(BitWriter& w, sim::InputCmd c);
[[nodiscard]] sim::InputCmd readInputCmd(BitReader& r);

// A run of commands: the first in full, each next one as one bit "same as the previous" or in full. The count is not in
// the stream; the caller's format carries it, and readCmdSeq reads exactly cmds.size() commands. It returns false
// when the stream ran out, leaving the unread commands as they were.
void writeCmdSeq(BitWriter& w, std::span<const sim::InputCmd> cmds);
[[nodiscard]] bool readCmdSeq(BitReader& r, std::span<sim::InputCmd> cmds);

// Commands for consecutive ticks: cmds[i] is for tick firstTick + i. Only the first `count` are meaningful.
struct InputRun {
    sim::Tick firstTick = 0;
    std::array<sim::InputCmd, kMaxInputsPerPacket> cmds{};
    int count = 0;
};

// Client to server, one per predicted tick (contract item 4). inputs is every unacknowledged input, oldest first,
// 1 to 12 of them; ackedSnapshot is the newest complete snapshot tick the client has decoded (contract item 5).
// timeMs is the client's clock in milliseconds, wrapping at 65,536, echoed back for its RTT (contract item 10).
struct InputUpMsg {
    InputRun inputs;
    std::optional<sim::Tick> ackedSnapshot;
    uint16_t timeMs = 0;
};

// Server to client, on odd ticks (contract item 3): the new inputs of the other seats, so a client predicting ahead
// of its snapshot does not have to repeat their levels.
struct RelayRun {
    uint8_t seat = 0;
    InputRun inputs; // inputs.count is 1 to kMaxRelayInputsPerSeat
};
// serverTick is S. runs[0..runCount) are in ascending seat order, one per seat. runCount 0 is valid.
struct InputRelayMsg {
    sim::Tick serverTick = 0;
    std::array<RelayRun, sim::kMaxKarts> runs{};
    int runCount = 0;
};

// encode writes m at the start of out and returns the bytes written. It returns 0, writing nothing, when out is too
// small or when m cannot be represented: a count outside its range, a first tick that makes a later tick wrap, a
// relay seat out of order, repeated or >= kMaxKarts, or a relay's first tick more than 128 before or 127 after S.
// decode returns false, leaving m unchanged, for anything encode would not have written (Wire.hpp's rule): a wrong
// type byte, a count out of range, a size other than the message's, a tick that wraps below 0.
[[nodiscard]] size_t encode(const InputUpMsg& m, std::span<uint8_t> out);
[[nodiscard]] bool decode(std::span<const uint8_t> in, InputUpMsg& m);
[[nodiscard]] size_t encode(const InputRelayMsg& m, std::span<uint8_t> out);
[[nodiscard]] bool decode(std::span<const uint8_t> in, InputRelayMsg& m);

// The client's own inputs: what it recorded for the last 64 ticks (for replays and resyncs) and what the server has not
// yet acknowledged (what to resend).
class InputSender {
  public:
    // The input for `tick`, canonicalised (m21). Called once per tick; a tick already in the history keeps its first
    // value, as the server's copy of it may be what it echoed already, and a tick 64 or more behind the newest is
    // ignored. Ticks may skip forward, as after a resync.
    void record(sim::Tick tick, sim::InputCmd cmd);

    // The server holds every input up to `tick` (a snapshot said so, contract item 5). An ack later than the newest
    // recorded tick is clamped to it, so a broken or hostile ack cannot make the client stop sending. Never goes back.
    void ackThrough(sim::Tick tick);

    // The recorded input of a tick in the newest 64 (the newest and the 63 before it); nullopt for any other tick and
    // for one that was skipped.
    [[nodiscard]] std::optional<sim::InputCmd> at(sim::Tick tick) const;

    // The newest tick recorded, or 0 before the first record.
    [[nodiscard]] sim::Tick newestRecorded() const { return newest_; }

    // The newest unacknowledged inputs ending at newestRecorded(): consecutive ticks, at most 12, none at or below the
    // ack. count 0 when nothing is unacknowledged.
    [[nodiscard]] InputRun unacked() const;

  private:
    static constexpr size_t kHistory = 64;
    struct Slot {
        sim::Tick tick = 0;
        sim::InputCmd cmd{};
        bool valid = false;
    };
    std::array<Slot, kHistory> slots_{};
    sim::Tick newest_ = 0;
    bool any_ = false;
    std::optional<sim::Tick> acked_;
};

// What the server applies to a seat for one tick.
struct AppliedInput {
    sim::InputCmd cmd;
    bool repeated = false; // nothing tagged for this tick had arrived, so cmd stands in from the previous tick
};

// One per seat on the server: the inputs a client sent, tagged with their ticks. Three jobs: apply exactly the input
// tagged for a tick, with a repeat of the levels when it has not arrived; merge the edges of an input that arrives
// after its tick was applied, so a press is not lost to a late packet; and measure how far ahead of the server's clock
// the client's inputs arrive, for the dilation (contract item 9).
//
// Everything a peer sends is untrusted: nothing here indexes with, or allocates from, a received value, and one seat's
// bytes cannot touch another seat's buffer.
//
// Ticks are the server's, as the caller passes them: receive() is told the next tick to apply, take() is called once
// per tick, in order. Both move the buffer's clock, which the lead window runs on.
class SeatInputBuffer {
  public:
    // Takes in a run of tagged inputs; nextServerTick is the tick the server applies next. Each input is
    // canonicalised first, then:
    //  - on time (tick >= next): stored; a tick that is already stored keeps its first value, so duplicates are
    //    idempotent;
    //  - late (tick < next): its edges (kFirePressed, kFireReleased and a release's charge) are merged into the next
    //    take(), OR for a press and the larger charge for a release. Each late tick merges at most once, whatever
    //    copies arrive: a tick that was stored, or merged, is a duplicate. So redundant copies of one input never fire
    //    twice;
    //  - too far ahead or too old (tick >= next + kMaxInputLeadTicks, or < next - kMaxInputLeadTicks): dropped and
    //    counted in droppedInputs(). The duplicate record covers only 64 ticks back, so an older input could merge
    //    again, and a press 3 s old would fire now.
    // The run also yields a lead sample (see leadTicks), even when all of it is dropped.
    // A run with count < 1 is ignored; one with count > kMaxInputsPerPacket is cut to that many.
    void receive(const InputRun& run, sim::Tick nextServerTick);

    // The newest tick of any input accepted, stored or merged late: what the server tells the client it holds. 0 before
    // the first.
    [[nodiscard]] sim::Tick newestReceived() const { return newestReceived_; }

    // The input to apply at `tick`: exactly the input tagged for it, or, when none arrived, the levels of the one
    // applied before (sim::levelsOnly; all zero before the first). Then the late edges merged since the last call are
    // OR-ed in, and the result is what the next missing tick repeats the levels of. Called once per tick, in order.
    [[nodiscard]] AppliedInput take(sim::Tick tick);

    // The lead: the minimum of the lead samples over the last 30 server ticks, or kLeadUnknown when there were none,
    // for 30 ticks without a run included. A sample is taken once per tick, from the first run that arrives with that
    // tick as its newest input: that tick minus the server's next tick, saturated to [-127, 127], so a sample never
    // wraps and never equals kLeadUnknown. Older inputs in a redundant run give no sample, and a lost packet gives none
    // rather than a low one. The window is counted in server ticks, as given to receive() and take().
    [[nodiscard]] int8_t leadTicks() const;

    // The stored inputs on consecutive ticks starting at tick + 1, at most 12: what the server holds ahead of a
    // snapshot at `tick`. count 0 when tick + 1 is not stored. firstTick is tick + 1 either way.
    [[nodiscard]] InputRun heldAfter(sim::Tick tick) const;

    // The newest inputs for the relay to seat `forClient`: the stored inputs on consecutive ticks ending at the newest
    // stored one, at most 4, that have not gone to that client yet. Each input goes to a client at most once; a client
    // that is not a seat (>= kMaxKarts) gets none. count 0 when nothing is new.
    [[nodiscard]] InputRun takeNewSinceLastRelay(uint8_t forClient);

    // The inputs dropped as too far ahead or too old, since the buffer was made.
    [[nodiscard]] uint32_t droppedInputs() const { return dropped_; }

  private:
    // The state of one tick in the 2 x 64 ticks the buffer tracks: [next - 64, next + 63]. A slot holds its tick, so a
    // tick of an older lap that has the same slot is never mistaken for it.
    static constexpr size_t kRing = 2 * kMaxInputLeadTicks;
    static constexpr int kLeadWindowTicks = 30;
    static constexpr size_t kLeadRing = 32;
    enum class SlotState : uint8_t { Empty, Stored, Merged };
    struct Slot {
        sim::Tick tick = 0;
        sim::InputCmd cmd{};
        SlotState state = SlotState::Empty;
    };
    struct LeadSample {
        sim::Tick arrival = 0; // the server tick it was taken at
        int8_t lead = 0;       // the minimum of that tick's samples
        bool valid = false;
    };

    void sampleLead(uint64_t newestTick, sim::Tick next);

    std::array<Slot, kRing> ring_{};
    sim::InputCmd previous_{};
    uint8_t pendingEdges_ = 0;  // late kFirePressed and kFireReleased, for the next take
    uint8_t pendingCharge_ = 0; // the largest late release's charge
    sim::Tick now_ = 0;
    sim::Tick newestReceived_ = 0;
    sim::Tick newestStored_ = 0;
    bool anyStored_ = false;
    std::optional<sim::Tick> lastSampledNewest_;
    std::array<LeadSample, kLeadRing> leadRing_{}; // by arrival tick; a few more slots than the window
    std::array<std::optional<sim::Tick>, sim::kMaxKarts> relayedThrough_{};
    uint32_t dropped_ = 0;
};

} // namespace kr::net
