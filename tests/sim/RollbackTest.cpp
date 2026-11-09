// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The rollback-with-quantisation gates (Task 19, ADR-004): "a server continuing from the quantised state and a client
// replaying from it must be bit-identical N ticks later", with N = 19, the worst-case correction. These are hard gates
// on every platform, since each compares two runs of one binary with each other. DeterminismTest.cpp holds the other
// half of the suite.
//
// The server run quantises each snapshot tick with quantizeNow and goes on; the variants then rewind with restore(q)
// and replay the recorded inputs, never by assigning a stored WorldState: the "quantised at" mark belongs to the tick,
// and a state that did not come through restore carries none (Simulation.hpp). A control run shows that the gate can
// fail: it injects a sweeper that keeps a hidden memory outside the WorldState.
#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/Phases.hpp"
#include "sim/Quantization.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/StateCodec.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/tools/MixedScenario.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace kr::sim;
using kr::core::kHalfPi;
using kr::core::kPi;
using kr::core::ScopedSimFpState;
using kr::core::Vec3;
using kr::test::InputTape;
using kr::test::KartInputs;
using kr::test::provingGroundsWorld;
using kr::test::setUpMixedScenario;
using namespace kr::sim::proving;

namespace {

constexpr uint64_t kSeed = 7;

// A fire tap per seat every 20 ticks, so that entities are spawned, evicted and hit while the snapshots are taken and
// replayed.
constexpr uint16_t kFirePressEveryTicks = 20;

// N: the worst-case correction replays 19 ticks (ADR-003 and ADR-004: 250 ms RTT).
constexpr int kReplayTicks = 19;

// The ticks the server quantises at. Under the sanitizers, two of them: each run is then 139 ticks.
#ifdef KR_SANITIZE
constexpr auto kSnapshotTicks = std::to_array<Tick>({60, 120});
#else
constexpr auto kSnapshotTicks = std::to_array<Tick>({60, 120, 180, 240, 300, 360, 420});
#endif
constexpr Tick kRunTicks = kSnapshotTicks.back() + kReplayTicks;
constexpr int kHashesPerSite = static_cast<int>(kSnapshotTicks.size()) * kReplayTicks; // 133 in a normal build

// R2: the client has predicted these seats' inputs for the 12 ticks before the snapshot, and predicted them wrongly.
constexpr Tick kMispredictedTicks = 12;
constexpr std::array<std::size_t, 3> kMispredictedSeats{2, 3, 5};

// The control mutant: what a sweeper that remembers the last displacement it swept adds to each result, in metres.
constexpr float kHiddenNudge = 2.0e-3f;

// The real sweeper, plus a memory that is not in the WorldState: it adds 2e-3 m along the previous sweep's direction to
// every result (S1's MutantHiddenSweep). A server that has run on and a client that has been mispredicting hold
// different memories, so a restore of the very same WorldState does not bring them back to one run.
class HiddenMemorySweeper final : public ChassisSweeper {
  public:
    explicit HiddenMemorySweeper(std::unique_ptr<ChassisSweeper> inner) : inner_(std::move(inner)) {}

    [[nodiscard]] SweepResult sweep(Vec3 from, kr::core::Quat rotation, Vec3 displacement) const override
    {
        SweepResult result = inner_->sweep(from, rotation, displacement);
        result.position = result.position + last_ * kHiddenNudge;
        last_ = kr::core::normalized(displacement);
        return result;
    }

  private:
    std::unique_ptr<ChassisSweeper> inner_;
    mutable Vec3 last_{};
};

[[nodiscard]] std::unique_ptr<ChassisSweeper> arenaSweeper()
{
    const ScopedSimFpState fpState;
    return makeArenaSweeper(*provingGroundsWorld(), HandlingDef{});
}

// One simulation on the proving grounds, carrying the control mutant's sweeper when asked. The mutant is declared
// first, so that it outlives the simulation that borrows it.
class Rig {
  public:
    explicit Rig(bool withMutant)
        : mutant_(withMutant ? std::make_unique<HiddenMemorySweeper>(arenaSweeper()) : nullptr),
          sim_(provingGroundsWorld(), HandlingDef{}, kSeed)
    {
        sim_.setSweeper(mutant_.get());
    }

    [[nodiscard]] Simulation& sim() { return sim_; }
    void advance(const KartInputs& inputs)
    {
        EventBuffer events;
        sim_.advance(inputs, events);
    }

  private:
    std::unique_ptr<HiddenMemorySweeper> mutant_;
    Simulation sim_;
};

// A std::string, not a const char*: a const char* returned from a function printed as "site 1" through INFO, so a
// failure did not say which site it came from.
[[nodiscard]] std::string siteName(Site site)
{
    return site == Site::Open ? "open" : "deck";
}

// What the server took at a snapshot tick S: the quantised world its snapshot carries, and its own hash after each of
// the next 19 ticks, which is what every client must reproduce.
struct Snapshot {
    Tick tick = 0;
    QuantizedWorld q;
    std::array<uint64_t, kReplayTicks> hashes{};
};

// The server's run of one site. The rig stays, because R0 rewinds the server itself.
struct ServerRun {
    Site site = Site::Open;
    bool mutant = false;
    std::unique_ptr<Rig> rig;
    InputTape tape;                  // the scripted drivers' inputs, recorded on an ordinary run
    std::vector<uint64_t> reference; // that ordinary run's hash after each tick
    std::vector<uint64_t> hashes;    // this run's hash after each tick
    std::vector<Snapshot> snapshots;
};

[[nodiscard]] const Snapshot* snapshotAt(const std::vector<Snapshot>& snapshots, Tick t)
{
    const auto found = std::ranges::find(snapshots, t, &Snapshot::tick);
    return found == snapshots.end() ? nullptr : &*found;
}

// The snapshot whose 19 replayed ticks include tick t, or null.
[[nodiscard]] const Snapshot* windowOf(const std::vector<Snapshot>& snapshots, Tick t)
{
    const auto found = std::ranges::find_if(
        snapshots, [t](const Snapshot& s) { return t >= s.tick && t < s.tick + static_cast<Tick>(kReplayTicks); });
    return found == snapshots.end() ? nullptr : &*found;
}

// The scripted drivers' inputs for the whole run come from an ordinary run, and the server then runs them through
// advance, taking q = quantizeNow() at each snapshot tick before the tick is stepped. With no mutant, that has to be
// the ordinary run again, since advance quantises the even ticks itself.
[[nodiscard]] ServerRun recordServer(Site site, bool mutant)
{
    ServerRun run;
    run.site = site;
    run.mutant = mutant;
    const kr::test::MixedScenarioRun ordinary =
        kr::test::driveMixedScenario(site, static_cast<int>(kRunTicks), kFirePressEveryTicks, kSeed);
    run.tape = ordinary.tape;
    run.reference = ordinary.hashes;
    run.rig = std::make_unique<Rig>(mutant);
    setUpMixedScenario(run.rig->sim(), site);
    for (Tick t = 0; t < kRunTicks; ++t) {
        if (std::ranges::find(kSnapshotTicks, t) != kSnapshotTicks.end()) {
            REQUIRE(run.rig->sim().state().tick == t);
            run.snapshots.push_back({t, run.rig->sim().quantizeNow(), {}});
        }
        run.rig->advance(run.tape[t]);
        const uint64_t hash = hashWorld(run.rig->sim().state());
        run.hashes.push_back(hash);
        if (!run.snapshots.empty() && t >= run.snapshots.back().tick &&
            t < run.snapshots.back().tick + static_cast<Tick>(kReplayTicks)) {
            run.snapshots.back().hashes[t - run.snapshots.back().tick] = hash;
        }
    }
    return run;
}

struct GateResult {
    int checked = 0;
    int mismatches = 0;
    int notMispredicted = 0; // R2: snapshots at which the client's own state already quantised to the server's q
    int notInSync = 0;       // R1: snapshots at which the client's own state did not quantise to the server's q
};

// Checks one replayed tick against what the server had.
void compare(GateResult& result, const Simulation& sim, uint64_t expected)
{
    ++result.checked;
    if (hashWorld(sim.state()) != expected) {
        ++result.mismatches;
    }
}

// R0: restore q on the world that took it, which has run on past the window, and replay the window's inputs.
[[nodiscard]] GateResult rewindSameWorld(ServerRun& server)
{
    GateResult result;
    Simulation& sim = server.rig->sim();
    for (const Snapshot& s : server.snapshots) {
        sim.restore(s.q);
        REQUIRE(sim.state().tick == s.tick);
        for (Tick i = 0; i < static_cast<Tick>(kReplayTicks); ++i) {
            server.rig->advance(server.tape[s.tick + i]);
            compare(result, sim, s.hashes[i]);
        }
    }
    return result;
}

// What the client thinks the mispredicted seats do at tick t: for the 12 ticks before a snapshot, they hold the input
// they had 13 ticks before it (its levels only: a repeated tap would fire again), with the steer negated.
[[nodiscard]] KartInputs predictedInputs(const ServerRun& server, Tick t)
{
    KartInputs inputs = server.tape[t];
    for (const Snapshot& s : server.snapshots) {
        if (t < s.tick && t + kMispredictedTicks >= s.tick) {
            for (const std::size_t seat : kMispredictedSeats) {
                InputCmd held = levelsOnly(server.tape[s.tick - kMispredictedTicks - 1][seat]);
                held.steer = static_cast<int8_t>(-held.steer);
                inputs[seat] = held;
            }
        }
    }
    return inputs;
}

// R1 (the same history) and R2 (mispredicted seats): a separate client world runs from tick 0, and at each snapshot
// tick restores q and replays the next 19 ticks with the true inputs. It then goes on in step with the server, so the
// next snapshot finds the client in the state the prediction left it in.
[[nodiscard]] GateResult restoreOnClient(const ServerRun& server, bool mispredict)
{
    GateResult result;
    Rig client(server.mutant);
    setUpMixedScenario(client.sim(), server.site);
    for (Tick t = 0; t < kRunTicks; ++t) {
        if (const Snapshot* s = snapshotAt(server.snapshots, t)) {
            REQUIRE(client.sim().state().tick == t);
            const bool sameAsServer = quantize(client.sim().state()) == s->q;
            if (mispredict) {
                result.notMispredicted += sameAsServer ? 1 : 0;
            } else {
                result.notInSync += sameAsServer ? 0 : 1;
            }
            client.sim().restore(s->q);
        }
        client.advance(mispredict ? predictedInputs(server, t) : server.tape[t]);
        if (const Snapshot* s = windowOf(server.snapshots, t)) {
            compare(result, client.sim(), s->hashes[t - s->tick]);
        }
    }
    return result;
}

// ---- the pinned pair ---------------------------------------------------------------------------------------------

// S1's rollbackPin: seat 0 parked against the bridge's railing, facing along it, and seat 1 driving into its side at
// 20 m/s and then pushing on at full throttle, so that the snapshots are taken while two karts are in contact with
// each other and one with the railing.
void placePinnedPair(Simulation& sim)
{
    const HandlingDef& h = sim.handling();
    const float faceZ = kBridgeZ0 + kRailThick;
    const float y = kBridgeTop + rideHeight(h);
    placeKart(sim.state().karts[0], h, {60.0f, y, faceZ + h.chassisRadius + 0.1f}, kHalfPi, 0.0f);
    placeKart(sim.state().karts[1], h, {60.0f, y, faceZ + h.chassisRadius + 3.5f}, kPi, 20.0f);
}

[[nodiscard]] KartInputs pinnedInputs(Tick t, Tick snapshotTick, bool mispredict)
{
    KartInputs inputs{};
    // The client's prediction of the pusher: it brakes for the 30 ticks before the snapshot.
    inputs[1].throttle = (mispredict && t + 30 >= snapshotTick) ? int8_t{-127} : int8_t{127};
    return inputs;
}

struct PinnedResult {
    GateResult gate;
    bool kartAgainstRailing = false;
    bool clientMispredicted = false;
};

[[nodiscard]] PinnedResult runPinned(Tick snapshotTick)
{
    PinnedResult result;
    EventBuffer events;
    Simulation server(provingGroundsWorld(), HandlingDef{}, kSeed);
    Simulation client(provingGroundsWorld(), HandlingDef{}, kSeed);
    placePinnedPair(server);
    placePinnedPair(client);
    StepDiagnostics lastTick;
    for (Tick t = 0; t < snapshotTick; ++t) {
        events.clear();
        server.advance(pinnedInputs(t, snapshotTick, false), events, &lastTick);
        client.advance(pinnedInputs(t, snapshotTick, true), events);
    }
    const QuantizedWorld q = server.quantizeNow();
    // Seat 0 sits on the railing: phase 3 finds it just clear of it, and it is phase 4, with seat 1 pressing on it,
    // that flags the wall contact.
    result.kartAgainstRailing = (server.state().karts[0].flags & kWallContact) != 0 && lastTick.kartContacts > 0;
    result.clientMispredicted = quantize(client.state()) != q;
    std::array<uint64_t, kReplayTicks> expected{};
    for (std::size_t i = 0; i < expected.size(); ++i) {
        events.clear();
        server.advance(pinnedInputs(snapshotTick + static_cast<Tick>(i), snapshotTick, false), events);
        expected[i] = hashWorld(server.state());
    }
    client.restore(q);
    for (std::size_t i = 0; i < expected.size(); ++i) {
        events.clear();
        client.advance(pinnedInputs(snapshotTick + static_cast<Tick>(i), snapshotTick, false), events);
        compare(result.gate, client, expected[i]);
    }
    return result;
}

} // namespace

TEST_SUITE("sim/gates") {
TEST_CASE("rollback: a restore of the server's quantised world replays to the server's hashes, 19 ticks on, at every "
          "snapshot")
{
    for (const Site site : {Site::Open, Site::Deck}) {
        INFO("site " << siteName(site));
        ServerRun server = recordServer(site, false);
        REQUIRE(server.snapshots.size() == kSnapshotTicks.size());
        // quantizeNow before advance is what advance does itself: the server's own run is the ordinary one.
        CHECK(server.hashes == server.reference);
        for (const Snapshot& s : server.snapshots) {
            // Not vacuous: the world moves on every one of the 19 ticks.
            CHECK(std::set<uint64_t>(s.hashes.begin(), s.hashes.end()).size() == s.hashes.size());
        }

        // R1 and R2 first: R0 rewinds the server's own rig, which is not needed after.
        const GateResult r1 = restoreOnClient(server, false);
        CHECK(r1.checked == kHashesPerSite);
        CHECK(r1.mismatches == 0);
        CHECK(r1.notInSync == 0);

        // R2: the client mispredicted seats 2, 3 and 5 for the 12 ticks before each snapshot. Its own state then
        // differs from what the server quantised, at every snapshot, so the replay from q is a real correction.
        const GateResult r2 = restoreOnClient(server, true);
        CHECK(r2.checked == kHashesPerSite);
        CHECK(r2.notMispredicted == 0);
        CHECK(r2.mismatches == 0);

        const GateResult r0 = rewindSameWorld(server);
        CHECK(r0.checked == kHashesPerSite);
        CHECK(r0.mismatches == 0);
    }
}

TEST_CASE("rollback with two karts pinned against the railing: every snapshot of S1's rollbackPin replays equal")
{
    for (const Tick snapshotTick : {Tick{24}, Tick{36}, Tick{48}, Tick{60}, Tick{72}}) {
        INFO("snapshot at tick " << snapshotTick);
        const PinnedResult r = runPinned(snapshotTick);
        // The pin is real when the snapshot is taken (seat 0 has been against the railing for ticks, and seat 1 has
        // not), and the client's state does differ from the server's, so the equal replays are not a coincidence.
        CHECK(r.kartAgainstRailing);
        CHECK(r.clientMispredicted);
        CHECK(r.gate.checked == kReplayTicks);
        CHECK(r.gate.mismatches == 0);
    }
}

TEST_CASE("rollback at exactly yaw 90 degrees: a restore must not quantise a second time")
{
    // Seat 0 is turned to exactly pi/2 and left at rest, so it still is at the snapshot. Quantising what a restore has
    // decoded would give it another rotation code (Quantization.hpp), so a restore that quantised would show here.
    for (const Tick snapshotTick : {Tick{0}, Tick{60}}) {
        INFO("snapshot at tick " << snapshotTick);
        const kr::test::MixedScenarioRun ordinary = kr::test::driveMixedScenario(
            Site::Open, static_cast<int>(snapshotTick) + kReplayTicks, kFirePressEveryTicks, kSeed);
        InputTape tape = ordinary.tape;
        for (KartInputs& inputs : tape) {
            inputs[0] = InputCmd{};
        }
        auto setUp = [](Simulation& sim) {
            setUpMixedScenario(sim, Site::Open);
            KartState& kart = sim.state().karts[0];
            const Vec3 where = kart.position;
            placeKart(kart, sim.handling(), where, kHalfPi, 0.0f);
        };
        auto advanceTo = [&](Simulation& sim, Tick from, Tick to) {
            EventBuffer events;
            for (Tick t = from; t < to; ++t) {
                events.clear();
                sim.advance(tape[t], events);
            }
        };

        Simulation server(provingGroundsWorld(), HandlingDef{}, kSeed);
        Simulation client(provingGroundsWorld(), HandlingDef{}, kSeed);
        Simulation requantising(provingGroundsWorld(), HandlingDef{}, kSeed);
        for (Simulation* sim : {&server, &client, &requantising}) {
            setUp(*sim);
            advanceTo(*sim, 0, snapshotTick);
        }
        const QuantizedWorld q = server.quantizeNow();

        // The hazard is live in this state: what a restore decodes, quantised again, is another code for seat 0.
        WorldState decoded;
        dequantize(q, decoded);
        REQUIRE(quantize(decoded).karts[0] != q.karts[0]);

        std::array<uint64_t, kReplayTicks> expected{};
        EventBuffer events;
        for (std::size_t i = 0; i < expected.size(); ++i) {
            events.clear();
            server.advance(tape[snapshotTick + i], events);
            expected[i] = hashWorld(server.state());
        }
        client.restore(q);
        requantising.restore(q);
        applyQuantization(requantising.state()); // the mistake: a restore that quantises what it decoded

        GateResult honest;
        GateResult mistaken;
        for (std::size_t i = 0; i < expected.size(); ++i) {
            events.clear();
            client.advance(tape[snapshotTick + i], events);
            compare(honest, client, expected[i]);
            events.clear();
            requantising.advance(tape[snapshotTick + i], events);
            compare(mistaken, requantising, expected[i]);
        }
        CHECK(honest.checked == kReplayTicks);
        CHECK(honest.mismatches == 0);
        // The same gate does see the mistake: every replayed tick differs from the server's.
        CHECK(mistaken.mismatches > 0);
    }
}

TEST_CASE("control: a sweeper with a hidden memory fails R0 and R2, so the gate can fail")
{
    int deckR2Mismatches = 0;
    for (const Site site : {Site::Open, Site::Deck}) {
        INFO("site " << siteName(site));
        ServerRun server = recordServer(site, true);
        // R1 has the same history as the server, so it has the same hidden memory too, and passes: the mutant is
        // visible only where the history differs, which is what R0 and R2 are.
        CHECK(restoreOnClient(server, false).mismatches == 0);
        const GateResult r2 = restoreOnClient(server, true);
        CHECK(r2.checked == kHashesPerSite);
        if (site == Site::Deck) {
            deckR2Mismatches = r2.mismatches;
        }
        const GateResult r0 = rewindSameWorld(server);
        CHECK(r0.checked == kHashesPerSite);
        CHECK(r0.mismatches >= 1);
    }
    // The memory is one sweep deep, so R2 sees it only when the last sweep before a snapshot is a mispredicted
    // kart's, or a kart's that one of them has touched: on the deck, where the karts are close, and not on the open
    // floor. So it is the deck's count that must be non-zero, not a sum that an open-floor change could satisfy.
    CHECK(deckR2Mismatches >= 1);
}
} // TEST_SUITE("sim/gates")
