// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The authoritative server of one match: it seats clients and server-driven seats, runs the simulation at 60 Hz on its
// clock, and sends each client its share of the protocol (the contract in net/model/Wire.hpp, items 1-10).
//
// One pump: drain the transport (handshakes, inputs and their acks, disconnects), then run each tick that is due, at
// most kMaxCatchUpTicksPerPump of them. Tick S, in this order:
//   1. every brain plans S + 12 into its seat's input buffer;
//   2. each occupied seat's input for S is taken from its buffer;
//   3. an even S is quantised, once, and each connected client gets a snapshot: a delta against the snapshot it last
//      acked when the ring still holds it, otherwise full parts, at most one set per second, or per resend timeout for
//      a client that has never acked (R19; an oversize delta is the exception: it always becomes full parts);
//   4. the tick is advanced, the observer sees it, and its events go to every connected client's outbox;
//   5. an odd S sends each client the other seats' new inputs.
#pragma once

#include "net/Clock.hpp"
#include "net/model/InputPipeline.hpp"
#include "net/model/SnapshotCodec.hpp"
#include "net/model/Wire.hpp"
#include "net/server/EventOutbox.hpp"
#include "net/transport/Transport.hpp"
#include "sim/Events.hpp"
#include "sim/Quantization.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace kr::net {

// How far ahead of the tick being run a server-side seat plans its input: ADR-004 and ADR-006's 200 ms.
inline constexpr int kBotPlanAheadTicks = 12;
// A stalled server catches up over several pumps and skips no tick (Review Focus 3).
inline constexpr int kMaxCatchUpTicksPerPump = 8;

struct MatchConfig {
    sim::ArenaDef arena = sim::provingGrounds();
    sim::HandlingDef handling{};
    uint64_t matchSeed = 1;
    // The seats a match offers, and how many must be occupied (clients plus brains) before the tick clock starts.
    uint8_t maxSeats = 8, expectedSeats = 1;
    sim::MatchRules rules{}; // M3: the match's rules, the same on every client (D1, D3); combat off by default
    uint8_t arenaId = 0;     // M5: the arena's id in ArenaIds, which Welcome carries with rules.combat and matchTicks
};

// A server-side seat's driver, in ADR-006's hook shape: the input for planTick, from the world as it is now.
using SeatBrain = std::function<sim::InputCmd(const sim::WorldState&, uint8_t seat, sim::Tick planTick)>;

// What one tick did, for the harness and the tests. It is the same for every client of the match.
struct ServerTickRecord {
    sim::Tick tick = 0;
    uint64_t hashAtTick = 0; // hashWorld at the start of the tick, after quantisation; 0 unless an observer is set
    std::array<AppliedInput, sim::kMaxKarts> applied{}; // the input each occupied seat ran on; empty seats are default
    uint8_t occupiedSeats = 0;
    uint8_t joinedSeats = 0; // seats placed since the previous tick: all of the first ones on tick 0
};

using TickObserver = std::function<void(const ServerTickRecord&, std::span<const sim::SimEvent>)>;

// What the server counted for one client's link. A disconnected client keeps its entry.
struct ClientLinkStats {
    uint8_t seat = 0;
    uint32_t deltaSnapshots = 0, fullSnapshots = 0;
    uint32_t oversizeFallbacks = 0; // deltas replaced by full parts because even the zero-event delta exceeded 1,360 B
    uint32_t skippedSnapshots = 0;  // even ticks with no usable baseline, within the full-set gap (R19)
    // Per snapshot sent, the due events the encoder was handed that did not fit it: a deferral count, not a backlog. An
    // event that misses several snapshots counts in each, and events beyond the 32-event handoff are not seen here
    // (the backlog is pendingEventsHighWater and eventOverflow).
    uint32_t deferredEvents = 0;
    uint32_t relays = 0, droppedInputs = 0, malformedPackets = 0, eventOverflow = 0, eventsResent = 0;
    size_t pendingEventsHighWater = 0;
    int8_t lastLead = kLeadUnknown;
    size_t pendingEvents = 0; // events waiting for their ack right now; 0 once the client has disconnected (m15)
};

// Used by one thread: the one that constructs it, as its Simulation's physics world is built and queried there
// (ADR-002). Large (about 250 KB of seat, outbox and snapshot-ring storage): put it on the heap on a small stack.
class MatchServer {
  public:
    MatchServer(MatchConfig cfg, Transport& transport, const Clock& clock);
    ~MatchServer();

    MatchServer(const MatchServer&) = delete;
    MatchServer& operator=(const MatchServer&) = delete;

    // Receive; run the ticks that are due; send. Every timestamp in it (the outbox's, the one-per-second rule, the
    // tick schedule) is the one reading of the injected clock that this call takes.
    void pump();
    // The next tick to run: the number of ticks run so far.
    [[nodiscard]] sim::Tick tick() const;
    [[nodiscard]] const sim::WorldState& state() const;

    // Occupies `seat` server-side, with its kart at the seat's spawn: bots in M4, scripted karts in M1. Call it before
    // the match starts: after the start, or for a seat that is taken or out of range, it is refused and logged. The
    // brain is called once per plan tick, in order: ticks 0-11 from the tick-0 state when the match starts, then S + 12
    // at S. Never copy a brain that has run: a std::function copy forks its state.
    void setSeatBrain(uint8_t seat, SeatBrain brain);
    // M5 D4 (Task 4). Before the start: `seat` is held for `peer`. That peer's Hello is seated there; once any seat is
    // reserved, a Hello from a peer with no free reservation gets Reject{MatchFull}. setSeatBrain on a reserved seat
    // whose peer has not said Hello takes it (D6's Hello deadline). False, changing nothing, after the start, or for a
    // seat that is out of range, occupied or already reserved.
    bool reserveSeat(uint8_t seat, PeerId peer);
    // Called after each tick is advanced, with that tick's events.
    void setTickObserver(TickObserver observer);

    // Whether expectedSeats are occupied, so that tick 0 has begun.
    [[nodiscard]] bool started() const;
    // One entry per client that was ever seated, in seat order. Brains have none.
    [[nodiscard]] std::vector<ClientLinkStats> linkStats() const;
    // The sum of EventBuffer::dropped over every tick run: events the step lost to its 32-event buffer.
    [[nodiscard]] uint32_t eventsDroppedInStep() const;
    // Queries its Simulation's PhysicsWorld made from another thread than its owner's: 0 in a correct program (M6).
    [[nodiscard]] uint64_t ownerThreadViolations() const;

  private:
    // One seat: a client's or a brain's. Indexed by seat number; nothing is keyed by peer (ADR-002 rule 5).
    struct Seat {
        enum class Kind : uint8_t { Empty, Client, Brain };
        Kind kind = Kind::Empty;
        bool connected = false; // a client that is still there to send to
        PeerId peer = 0;
        std::optional<PeerId> reservedFor; // M5 D4: only this peer's Hello takes the seat
        SeatInputBuffer inputs;
        SeatBrain brain;
        EventOutbox outbox;
        std::optional<sim::Tick> acked; // the newest snapshot the client acked that the ring still held: its baseline
        std::optional<int64_t> lastFullUs;
        uint16_t echoMs = 0; // the newest InputUp's timeMs
        ClientLinkStats stats;
    };
    struct RingSlot {
        sim::QuantizedWorld q;
        bool valid = false;
    };

    void receive(const TransportEvent& event, int64_t nowUs);
    void onHello(PeerId peer, std::span<const uint8_t> bytes);
    void onInputUp(Seat& seat, std::span<const uint8_t> bytes, int64_t nowUs);
    void onDisconnected(PeerId peer);
    void startIfReady(int64_t nowUs);
    void placeSeat(uint8_t seat);
    void planBrain(uint8_t seat, sim::Tick planTick);
    void runTick(int64_t nowUs);
    void sendSnapshots(sim::Tick s, const std::array<AppliedInput, sim::kMaxKarts>& applied, int64_t nowUs);
    void sendSnapshot(Seat& seat, sim::Tick s, int64_t nowUs);
    void sendFullParts(Seat& seat, sim::Tick s, int64_t nowUs);
    void markSnapshotSent(Seat& seat, sim::Tick s, int64_t nowUs, int eventsWritten);
    void sendRelays(sim::Tick s);
    [[nodiscard]] const sim::QuantizedWorld* baselineFor(const Seat& seat, sim::Tick s) const;
    [[nodiscard]] const sim::QuantizedWorld* ringAt(sim::Tick tick) const;
    [[nodiscard]] Seat* clientOf(PeerId peer);
    [[nodiscard]] int occupiedCount() const;
    [[nodiscard]] uint8_t occupiedMask() const;

    MatchConfig cfg_;
    Transport& transport_;
    const Clock& clock_;
    sim::Simulation sim_;
    sim::EventBuffer events_;
    std::array<Seat, sim::kMaxKarts> seats_{};
    std::array<RingSlot, kBaselineRing> ring_{};
    // Built once per snapshot tick (the state and the inputs) and then completed per client (the header and the
    // events).
    SnapshotContent content_;
    SnapshotParts parts_;
    std::array<uint8_t, kMaxPacketPayload> packet_{};
    TickObserver observer_;
    bool started_ = false;
    bool reserved_ = false; // a seat was reserved: only members are seated (M5 D4)
    int64_t startUs_ = 0;   // the clock reading at which tick 0 began
    uint8_t joinedSinceLastTick_ = 0;
    sim::Tick ticksRun_ = 0; // counted by runTick() alone, so that it can check the state's own clock
    uint32_t eventsDropped_ = 0;
};

} // namespace kr::net
