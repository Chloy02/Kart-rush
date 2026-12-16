// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// One player's view of a match, and the client half of the rollback netcode (Task 21, ADR-004; net/model/Wire.hpp's
// contract). It joins the server, and then runs the simulation ahead of the snapshots it receives:
//   - every tick it samples the local input, steps the world on it and on a best guess of every other input, and sends
//     the input up (one InputUp per predicted tick);
//   - when a snapshot at S arrives it compares it with what it predicted for S. If the state or any input from S on
//     differs it restores the snapshot and replays S up to the present on the best inputs it now knows. Error smoothing
//     hides the jump; the event ledger turns the replayed events into one play, confirm or cancel each;
//   - the server reports how far ahead the client's inputs arrive (the lead), and the tick clock runs a little faster
//     or slower until it is 1-3 ticks. A client that is too far off, or that stalled, resyncs from the newest snapshot.
// The loop's order is fixed (PredictedClient.cpp): drain, sync or reconcile, resync, due ticks.
// M5 D14 holds back a predicted wreck until it is certain (every occupied seat's input known from the reconciled
// snapshot through its tick) or confirmed, and presented() shows the kart as it was until then. M5 D15 smooths the
// drawn rotation as M1 smooths the position.
//
// Used by one thread, which constructs it, pumps it and reads it: its simulation builds and queries its physics world
// on that thread (ADR-002). The decoder (about 100 KB) is on the heap, so the client itself is small enough for a
// small thread stack.
#pragma once

#include "core/Pose.hpp"
#include "core/Vec3.hpp"
#include "net/Clock.hpp"
#include "net/client/ErrorSmoother.hpp"
#include "net/client/EventLedger.hpp"
#include "net/client/InputRecord.hpp"
#include "net/client/StateHistory.hpp"
#include "net/client/TickClock.hpp"
#include "net/model/InputPipeline.hpp"
#include "net/transport/Transport.hpp"
#include "sim/Events.hpp"
#include "sim/Quantization.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/match/MatchState.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace kr::net {

class SnapshotDecoder;
struct SnapshotContent;

// The pose alpha of the way from `from` to `to`, alpha clamped to [0, 1]: positions lerped, rotations normalised-lerped
// on the shorter arc (q and -q are one rotation). Positions more than ADR-004's snap distance (2 m) apart give `to`
// whatever alpha, so a teleport (the kill-height re-placement, a join, a snapped correction) is never drawn as a slide.
[[nodiscard]] core::Pose interpolatePose(const core::Pose& from, const core::Pose& to, float alpha);

// The local player's input for `tick`, asked once per predicted tick, given the predicted world and the client's seat.
// A tick that was sent is never asked for again, not even after a resync that moves the clock back.
using LocalInputSource = std::function<sim::InputCmd(const sim::WorldState& predicted, uint8_t seat, sim::Tick tick)>;

struct ClientConfig {
    sim::ArenaDef arena = sim::provingGrounds();
    sim::HandlingDef handling{};
    sim::MatchRules rules{}; // M3: the server's rules, set on both ends (D1, D3; M5 puts the length in Welcome)
    uint8_t arenaId = 0;     // M5: the arena's id in ArenaIds, checked against Welcome's (D5)
};

// Why the client replayed, or resynced, at a snapshot.
enum class ReplayTrigger : uint8_t { None, FirstSync, StateMismatch, InputMismatch, Resync };

// One reconciled snapshot: its tick, the one reconciled before it (0 for the first) and what was done about it. When
// several snapshots arrive in one pump, only the newest is reconciled: the others are processed, and skipped here. A
// resync with no new snapshot (a lead or a due-tick one) logs {S, S, Resync} with the tick of the snapshot it restores,
// an empty window, and that tick may already be in the log with trigger None: treat previousSnapshotTick ==
// snapshotTick as a window of no ticks.
struct ReconcileRecord {
    sim::Tick snapshotTick = 0;
    sim::Tick previousSnapshotTick = 0;
    ReplayTrigger trigger = ReplayTrigger::None;
};

// One simulated tick, logged on every step, replays included. hashAtTick is hashWorld of the state at the START of
// `tick`, after the quantisation of an even tick, which is what the server's state is at that tick when the client was
// right. pass is 0 for a tick run for the first time and, for a tick re-run by a replay or a resync, the number of
// that replay (1, 2, ...), so the last entry logged for a tick is the one that stands.
struct TickLogEntry {
    sim::Tick tick = 0;
    std::array<sim::InputCmd, sim::kMaxKarts> used{};
    uint8_t guessedSeats = 0;  // bit i: the input of seat i was a guess
    uint8_t occupiedSeats = 0; // from the newest snapshot the client held at that step
    uint64_t hashAtTick = 0;
    uint32_t pass = 0;
};

struct ClientStats {
    uint32_t snapshotsApplied = 0; // complete snapshots processed
    uint32_t corrections = 0;      // replays caused by a mismatch (a resync is counted in resyncs, not here)
    uint32_t replayedTicks = 0;    // ticks stepped again by a replay or a resync
    uint32_t resyncs = 0;          // > 8 ticks due at once, a lead beyond +-16, or a snapshot out of the history (m17)
    uint32_t stalls = 0; // silences of 2 s or more, counted once each: no packet received (m17); before the first sync
                         // too, so a lost first full set or a lobby wait counts (M5 adds timeouts)
    uint32_t malformedPackets = 0;            // packets that were not one valid message for their channel, dropped
    uint32_t eventsDropped = 0;               // EventBuffer::dropped of the ticks the client ran for the first time
    int64_t srttUs = 0;                       // smoothed RTT, RFC 6298 (m16); 0 until the first sample
    std::vector<float> localCorrectionMeters; // raw, before smoothing: one entry per correction, the own kart's move
    float rate = 1.0f;                        // the tick clock's speed: 1 +- 5% (time dilation)
    uint32_t staleSnapshots = 0;         // snapshots or parts that were not newer than the newest complete one, dropped
    uint32_t tentativeWrecksDropped = 0; // M5 D14: predicted wrecks never shown, as a replay or the horizon undid them
};

class PredictedClient {
  public:
    PredictedClient(ClientConfig cfg, Transport& transport, const Clock& clock, LocalInputSource input);
    ~PredictedClient();

    PredictedClient(const PredictedClient&) = delete;
    PredictedClient& operator=(const PredictedClient&) = delete;

    // Receive; run the ticks that are due; send. The ledger's actions of the previous pump are cleared at its start, so
    // a caller reads ledger().actions() between pumps, once, and the ledger never grows without bound.
    void pump();
    // Whether the server has given this client a seat (Welcome).
    [[nodiscard]] bool joined() const;
    // The seat from Welcome; sim::kNoSeat until then.
    [[nodiscard]] uint8_t seat() const;
    // The predicted world: at the start of predictedTick().
    [[nodiscard]] const sim::WorldState& predicted() const;
    // What to draw (M5 D14, Task 6): predicted(), except that a seat with a tentative wreck shows its KartState from
    // the start of that wreck's tick (the history), held while the wreck is tentative, even once that tick has left the
    // 64-tick history (review M6). Read between pumps (P5).
    [[nodiscard]] const sim::WorldState& presented() const;
    // The transport has not said Disconnected.
    [[nodiscard]] bool connected() const;
    // A Reject, or (Task 6) a Welcome that differs from the config: the server's match is not this client's.
    [[nodiscard]] bool rejected() const;

    // Whether a first complete snapshot has put the client on the server's timeline, so it predicts and sends inputs.
    [[nodiscard]] bool synced() const;
    // The next tick to predict; 0 until synced().
    [[nodiscard]] sim::Tick predictedTick() const;
    // The predicted position plus the smoothing offset: where the newest prediction draws the kart.
    [[nodiscard]] core::Vec3 renderPosition(uint8_t seat) const;

    // Presentation only (ADR-004: nothing here reaches WorldState or a hash). Read between pumps, on this thread; it
    // needs no simulation floating-point state.
    // tickProgress of the tick clock: how far nowUs is through the tick run last; 0 until synced(), and right after a
    // resync.
    [[nodiscard]] float renderAlpha(int64_t nowUs) const;
    // The pose to draw `seat` with, one tick behind the prediction (D10): interpolatePose from the pose at the start of
    // the tick run last to the newest, by alpha. Each pose is the smoothed position (renderPosition) and the
    // simulation's normalised rotation, smoothed too since M5 (D15: ErrorSmoother::renderRotation). A first sync and a
    // resync snap, so both are the same pose then. An empty seat, or one out of range, gives the identity pose. M5
    // (D14): a seat with a tentative wreck gets the held pose of presented(), its position and normalised rotation, at
    // both ends, so nothing draws the wreck early (review I4).
    [[nodiscard]] core::Pose renderPose(uint8_t seat, float alpha) const;
    // The tick clock's speed, also in stats().rate.
    [[nodiscard]] float rate() const { return tickClock_.rate(); }

    [[nodiscard]] EventLedger& ledger() { return ledger_; }
    [[nodiscard]] const EventLedger& ledger() const { return ledger_; }
    // The match block of the newest processed snapshot: the scoreboard's, as the score waits for the server (ADR-004).
    // All-zero before the first one. M3: protocol 1 carries no block, so it stays zero until Task 2's protocol 2.
    [[nodiscard]] const sim::MatchState& confirmedMatch() const { return newest_.match; }
    [[nodiscard]] const sim::MatchRules& rules() const { return sim_.rules(); }
    [[nodiscard]] const ClientStats& stats() const { return stats_; }
    [[nodiscard]] const ErrorSmoother& smoother() const { return smoother_; }
    // For ownerThreadViolations() in Task 22a.
    [[nodiscard]] const sim::Simulation& simulation() const { return sim_; }
    // Queries of its simulation's PhysicsWorld made from another thread than the one that built it: 0 in a correct
    // program. An accessor of its own, as rule P1 keeps sim/world/PhysicsWorld.hpp out of src/game (M2 review I2).
    [[nodiscard]] uint64_t ownerThreadViolations() const;

    // Audit hooks (Task 22a), called on this thread from pump().
    void setTickLog(std::function<void(const TickLogEntry&)> log) { tickLog_ = std::move(log); }
    void setReconcileLog(std::function<void(const ReconcileRecord&)> log) { reconcileLog_ = std::move(log); }

  private:
    using Poses = std::array<core::Pose, sim::kMaxKarts>;
    struct Gathered {
        std::array<sim::InputCmd, sim::kMaxKarts> inputs{};
        uint8_t guessedSeats = 0;
    };

    void drain(int64_t nowUs);
    void onWelcome(std::span<const uint8_t> bytes, int64_t nowUs);
    void onRelay(std::span<const uint8_t> bytes);
    void onSnapshotPacket(std::span<const uint8_t> bytes, int64_t nowUs);
    void absorb(const SnapshotContent& content, int64_t nowUs);
    void noteStall(int64_t nowUs, bool packetArrived);
    void addRttSample(int64_t sampleUs);
    void noteEcho(uint16_t echoMs, int64_t nowUs);

    void reconcile(int64_t nowUs);
    void firstSync(int64_t nowUs);
    void resync(int64_t nowUs);
    void replayMismatch();
    [[nodiscard]] bool inputsDiffer(sim::Tick from) const;
    [[nodiscard]] Gathered gather(sim::Tick tick) const;
    // M5 D14: every occupied seat's input at `tick` is known: applied or forwarded, or our own, which counts only while
    // the newest reported lead is >= 2 or the server has said it holds it (review I3).
    [[nodiscard]] bool inputsKnown(sim::Tick tick) const;
    // M5 D14, after each reconcile at S: the tentative wrecks before S are dropped, and those through certainEnd_ play.
    void settleWrecks();
    // M5 D14: presented() and the held seats, at the end of each pump.
    void holdTentativeWrecks();
    void stepTick(sim::Tick tick, const Gathered& in, uint32_t pass);
    // Restores the newest snapshot and steps its tick up to `to` (exclusive) on the best inputs, never sampling the
    // source. The ledger and the smoother are not touched: callers differ in what they do about them.
    void replayTo(sim::Tick to, uint32_t pass);
    void runDueTicks(int64_t nowUs);
    void runTick(sim::Tick tick, int64_t nowUs);
    void sendInputUp(int64_t nowUs);
    void sendHello(int64_t nowUs);
    // Every seat's simulated position and rotation, now: what a correction moves.
    [[nodiscard]] Poses simPoses() const;
    // Every seat's renderPosition and normalised rotation, now.
    [[nodiscard]] Poses smoothedPoses() const;
    void logReconcile(ReplayTrigger trigger);

    Transport& transport_;
    const Clock& clock_;
    LocalInputSource input_;
    sim::Simulation sim_;
    sim::EventBuffer events_;
    std::unique_ptr<SnapshotDecoder> decoder_;
    StateHistory history_;
    InputSender sender_;
    InputRecord record_;
    EventLedger ledger_;
    ErrorSmoother smoother_;
    TickClock tickClock_;
    ClientStats stats_;
    Poses previousPoses_{}; // at the start of the tick run last
    Poses currentPoses_{};  // at the start of the next tick: the newest prediction, smoothed
    std::function<void(const TickLogEntry&)> tickLog_;
    std::function<void(const ReconcileRecord&)> reconcileLog_;

    bool connected_ = false;
    bool disconnected_ = false; // the transport said Disconnected: for good, as an endpoint connects once
    bool joined_ = false;
    bool rejected_ = false;
    bool synced_ = false;
    uint8_t seat_ = sim::kNoSeat;

    // The newest complete snapshot, which a replay or a resync restores.
    sim::QuantizedWorld newest_;
    sim::Tick newestTick_ = 0;
    bool havePending_ = false;       // a snapshot has been processed and not yet reconciled
    sim::Tick lastReconciled_ = 0;   // the tick of the snapshot reconciled before newest_
    sim::Tick leadIgnoreBefore_ = 0; // lead reports from snapshots before this tick are the server's pre-resync window
    // M5 D14: the inputs of [S, certainEnd_) are known, S being the snapshot reconciled last; nothing is certain at 0.
    sim::Tick certainEnd_ = 0;
    bool earlyInputs_ = false;  // the newest snapshot reports our lead >= 2 ticks (I3); unknown is not
    sim::Tick ownHeldEnd_ = 0;  // the newest snapshot says the server holds our inputs on [S, ownHeldEnd_)
    sim::WorldState presented_; // predicted() with the held seats patched; meaningful while heldSeats_ != 0
    uint8_t heldSeats_ = 0;     // bit i: seat i has a tentative wreck, and is shown as before it
    std::array<sim::KartState, sim::kMaxKarts> heldKarts_{}; // each held seat's pose, kept past the 64-tick history
    uint8_t arenaId_ = 0;                                    // the config's, checked against Welcome's (D5)
    uint8_t occupiedSeats_ = 0;
    uint32_t replayPass_ = 0;
    bool anyRun_ = false;
    sim::Tick highestRun_ = 0; // the newest tick ever stepped, so that a tick run again is known
    bool anyRecorded_ = false; // the input source has been asked at least once

    // Timing, in the client's Clock.
    bool haveSrtt_ = false;
    bool sentInputUp_ = false;
    int64_t firstInputUpUs_ = 0;
    bool anyPumped_ = false;
    bool lateRead_ = false; // this pump is long after the previous one: its packets waited in the transport
    int64_t lastPumpUs_ = 0;
    int64_t lastPacketUs_ = 0;
    bool silenceCounted_ = false;
};

} // namespace kr::net
