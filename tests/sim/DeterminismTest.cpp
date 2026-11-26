// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The determinism gates (Task 19, ADR-002): the same inputs give the same worlds, whatever order the broadphase finds
// geometry in, and two goldens hold the Linux-generated hashes: the per-tick hashes of a recorded 600-tick deck, and
// the hashes of 2,000 resting kart pairs, which reach the pair-sorting keys the deck never does. The cases that compare
// runs of one binary with each other are hard gates on every platform; the goldens are hard on Linux and tracked under
// Wine (_WIN32), where a different libm or a different compiler may round differently (ADR-002). RollbackTest.cpp
// holds the other half of the suite: restore and replay.
#include "core/Hash.hpp"
#include "core/MathUtil.hpp"
#include "sim/Events.hpp"
#include "sim/Phases.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/StateCodec.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchState.hpp"
#include "sim/tools/MixedScenario.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <doctest/doctest.h>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <vector>

#ifndef KR_FIXTURE_DIR
#error "KR_FIXTURE_DIR is set by CMakeLists.txt for kr_tests: the tests/fixtures directory itself"
#endif

using namespace kr::sim;
using kr::core::kFnvOffset;
using kr::core::kHalfPi;
using kr::core::kTwoPi;
using kr::test::InputTape;
using kr::test::KartInputs;
using kr::test::MixedScenarioRun;
using kr::test::provingGroundsWorld;
using kr::test::setUpMixedScenario;
using namespace kr::sim::proving;

namespace {

// The match seed of every run here, which is Simulation's own default: the golden hashes depend on it.
constexpr uint64_t kSeed = 1;

// Fire taps, one per seat every 30 ticks, so that the runs spawn, hit with and evict entities as well as drive: the
// golden then pins the entity phase too, and not only the karts.
constexpr uint16_t kFirePressEveryTicks = 30;

// The recorded run is 600 ticks of the deck with 20 entities. Under the sanitizers every run is 120 ticks, and the
// golden comparison covers the first 120 lines of the file (the first 120 ticks are the same ticks, whatever the
// length).
constexpr int kGoldenTicks = 600;
#ifdef KR_SANITIZE
constexpr int kRunTicks = 120;
#else
constexpr int kRunTicks = 600;
#endif

// The dense patch's run is 150 ticks: the karts fall for 31 and then sit on a patch whose every sweep finds thousands
// of triangles, which the sanitizers make very slow, so there it stops at 90, 30 ticks after the throttle goes on.
#ifdef KR_SANITIZE
constexpr int kDenseTicks = 90;
#else
constexpr int kDenseTicks = 150;
#endif

[[nodiscard]] std::string fixturePath(const char* name)
{
    return std::string(KR_FIXTURE_DIR) + "/" + name;
}

// The tick of the first difference between two hash lists, or -1 when they are the same list.
[[nodiscard]] int firstDifference(const std::vector<uint64_t>& a, const std::vector<uint64_t>& b)
{
    const std::size_t common = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < common; ++i) {
        if (a[i] != b[i]) {
            return static_cast<int>(i);
        }
    }
    return a.size() == b.size() ? -1 : static_cast<int>(common);
}

[[nodiscard]] std::size_t distinct(const std::vector<uint64_t>& hashes)
{
    return std::set<uint64_t>(hashes.begin(), hashes.end()).size();
}

// A world of the proving grounds, built here with the default handling: an ordinary one, or one whose broadphase is
// left as a different tree (the same bodies, the same BodyIDs).
[[nodiscard]] std::shared_ptr<const PhysicsWorld> buildProvingWorld(bool perturbBroadPhase)
{
    WorldBuildOptions options;
    options.perturbBroadPhase = perturbBroadPhase;
    return std::make_shared<const PhysicsWorld>(provingGrounds(), HandlingDef{}, options);
}

// The perturbed world for the cases that only compare simulations with it, built once per thread, as the ordinary one
// is (SimHarness.hpp). The case that counts what a world's queries find builds its own.
[[nodiscard]] std::shared_ptr<const PhysicsWorld> sharedPerturbedWorld()
{
    thread_local const std::shared_ptr<const PhysicsWorld> world = buildProvingWorld(true);
    return world;
}

// M1's goldens were recorded over M1's whole world, which is now the first 3,448 serialised bytes: the match block
// follows it (M3 D2). Nothing writes the block with combat off, so the goldens hash that prefix, and require the block
// to be zero.
constexpr std::size_t kM1WorldBytes = kSerializedWorldBytes - sizeof(MatchState);
static_assert(kM1WorldBytes == 3448);

[[nodiscard]] uint64_t hashM1World(const WorldState& w)
{
    REQUIRE_MESSAGE(w.match == MatchState{}, "the match block is not zero with combat off (tick " << w.tick << ")");
    std::array<uint8_t, kSerializedWorldBytes> bytes;
    (void)serializeWorld(w, bytes);
    return kr::core::fnv1a64(std::as_bytes(std::span{bytes}.first<kM1WorldBytes>()));
}

// A recorded tape through advance on `world`, with the mixed scenario of `site` set up: the hash after each tick.
[[nodiscard]] std::vector<uint64_t> replayOn(const std::shared_ptr<const PhysicsWorld>& world, Site site,
                                             const InputTape& tape, uint64_t (*hash)(const WorldState&) = hashWorld)
{
    Simulation simulation(world, HandlingDef{}, kSeed);
    setUpMixedScenario(simulation, site);
    EventBuffer events;
    std::vector<uint64_t> hashes;
    for (const KartInputs& inputs : tape) {
        events.clear();
        simulation.advance(inputs, events);
        hashes.push_back(hash(simulation.state()));
    }
    return hashes;
}

// ---- the golden fixture ------------------------------------------------------------------------------------------

// sim-deck-600.inputs: "KRIN", a u16 version, a u16 seat count, a u32 tick count (all little-endian), then the ticks in
// order, each with the seats in order, each input as its four bytes (steer, throttle, buttons, charge). Both files
// (.inputs and .hashes) were recorded from the mixed scenario on the deck with 20 entities, seed 1 and a fire tap every
// 30 ticks, which is what a regeneration (KR_WRITE_FIXTURES=1) runs again.
constexpr std::array<uint8_t, 4> kInputsMagic{'K', 'R', 'I', 'N'};
constexpr uint16_t kInputsVersion = 1;
constexpr std::size_t kInputsHeaderBytes = 12;

void putLittleEndian(std::vector<uint8_t>& out, uint32_t value, int bytes)
{
    for (int i = 0; i < bytes; ++i) {
        out.push_back(static_cast<uint8_t>((value >> (8 * i)) & 0xFFu));
    }
}

[[nodiscard]] uint32_t getLittleEndian(const std::vector<uint8_t>& in, std::size_t at, int bytes)
{
    uint32_t value = 0;
    for (int i = 0; i < bytes; ++i) {
        value |= static_cast<uint32_t>(in[at + static_cast<std::size_t>(i)]) << (8 * i);
    }
    return value;
}

[[nodiscard]] std::vector<uint8_t> encodeInputs(const InputTape& tape)
{
    std::vector<uint8_t> bytes(kInputsMagic.begin(), kInputsMagic.end());
    putLittleEndian(bytes, kInputsVersion, 2);
    putLittleEndian(bytes, kMaxKarts, 2);
    putLittleEndian(bytes, static_cast<uint32_t>(tape.size()), 4);
    for (const KartInputs& inputs : tape) {
        for (const InputCmd& cmd : inputs) {
            bytes.push_back(static_cast<uint8_t>(cmd.steer));
            bytes.push_back(static_cast<uint8_t>(cmd.throttle));
            bytes.push_back(cmd.buttons);
            bytes.push_back(cmd.charge);
        }
    }
    return bytes;
}

[[nodiscard]] InputTape decodeInputs(const std::vector<uint8_t>& bytes)
{
    REQUIRE_MESSAGE(bytes.size() >= kInputsHeaderBytes, "the inputs fixture is shorter than its header");
    REQUIRE(std::equal(kInputsMagic.begin(), kInputsMagic.end(), bytes.begin()));
    REQUIRE(getLittleEndian(bytes, 4, 2) == kInputsVersion);
    REQUIRE(getLittleEndian(bytes, 6, 2) == static_cast<uint32_t>(kMaxKarts));
    const uint32_t ticks = getLittleEndian(bytes, 8, 4);
    REQUIRE(ticks == static_cast<uint32_t>(kGoldenTicks));
    REQUIRE(bytes.size() == kInputsHeaderBytes + std::size_t{ticks} * kMaxKarts * sizeof(InputCmd));
    InputTape tape(ticks);
    std::size_t at = kInputsHeaderBytes;
    for (KartInputs& inputs : tape) {
        for (InputCmd& cmd : inputs) {
            cmd.steer = static_cast<int8_t>(bytes[at]);
            cmd.throttle = static_cast<int8_t>(bytes[at + 1]);
            cmd.buttons = bytes[at + 2];
            cmd.charge = bytes[at + 3];
            at += sizeof(InputCmd);
        }
    }
    return tape;
}

[[nodiscard]] std::string hex16(uint64_t value)
{
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string text(16, '0');
    for (int i = 15; i >= 0; --i, value >>= 4u) {
        text[static_cast<std::size_t>(i)] = kDigits[value & 0xFu];
    }
    return text;
}

[[nodiscard]] std::vector<uint64_t> readHashes(const std::string& path)
{
    std::ifstream in(path);
    REQUIRE_MESSAGE(in.is_open(), "cannot open the golden fixture " << path);
    std::vector<uint64_t> hashes;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        uint64_t value = 0;
        const char* const end = line.data() + line.size();
        const auto [stop, error] = std::from_chars(line.data(), end, value, 16);
        const bool wellFormed = line.size() == 16 && error == std::errc{} && stop == end;
        REQUIRE_MESSAGE(wellFormed, "malformed line in " << path << ": '" << line << "'");
        hashes.push_back(value);
    }
    return hashes;
}

void writeFixtures(const InputTape& tape, const std::vector<uint64_t>& hashes)
{
    const std::vector<uint8_t> bytes = encodeInputs(tape);
    std::ofstream inputs(fixturePath("sim-deck-600.inputs"), std::ios::binary | std::ios::trunc);
    REQUIRE(inputs.is_open());
    inputs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    std::ofstream lines(fixturePath("sim-deck-600.hashes"), std::ios::trunc);
    REQUIRE(lines.is_open());
    for (const uint64_t hash : hashes) {
        lines << hex16(hash) << '\n';
    }
    REQUIRE(inputs.good());
    REQUIRE(lines.good());
}

// ---- the dense patch ---------------------------------------------------------------------------------------------

struct DenseRun {
    std::vector<uint64_t> hashes;
    uint64_t hitOverflow = 0; // query hits beyond the 48 cap, summed over every tick's casts and recovery passes
};

// S1's runDense: two karts fall onto the shared corner of the dense bumpy patch's four bodies, where a chassis query
// finds far more than 48 triangles, then drive on over it.
[[nodiscard]] DenseRun runDense(const std::shared_ptr<const PhysicsWorld>& world)
{
    const HandlingDef h;
    Simulation simulation(world, h, kSeed);
    const float ride = rideHeight(h);
    const float centreX = kDenseX0 + 0.5f * kDenseSize;
    const float centreZ = kDenseZ0 + 0.5f * kDenseSize;
    placeKart(simulation.state().karts[0], h, {centreX - 0.6f, ride + 3.0f, centreZ + 0.05f}, kHalfPi, 2.0f);
    placeKart(simulation.state().karts[1], h, {centreX + 0.3f, ride + 4.0f, centreZ - 1.2f}, 0.3f, 1.0f);
    DenseRun run;
    EventBuffer events;
    StepDiagnostics diag;
    for (int t = 0; t < kDenseTicks; ++t) {
        KartInputs inputs{};
        // S1's setInput(slot, throttle, steer) scaled a float by 127 and truncated: 0.6, 0.5 and 0.4.
        inputs[0].throttle = t < 60 ? 0 : 76;
        inputs[1].throttle = t < 60 ? 0 : 63;
        inputs[1].steer = t < 60 ? 0 : 50;
        events.clear();
        simulation.advance(inputs, events, &diag);
        run.hitOverflow += diag.hitOverflow;
        run.hashes.push_back(hashWorld(simulation.state()));
    }
    return run;
}

// ---- the order a pair of karts is sorted in ------------------------------------------------------------------------

// Phase 4 sorts every pair by position (x, then z, then y; the seat only for bitwise-equal positions) before it takes
// the pair's normal, and the sort is rounding-only: either order gives the same physics to within the last bit, and
// nearly always to the bit. Nothing but a golden sees it, and the 600-tick deck does not (its karts' x differ, so the
// z and y keys are never reached). This run reaches them: two karts at rest at one x, the one with the lower z the
// higher one, so that a z-first and a y-first sort disagree, and the seats given either way round. About one such pair
// in 140 changes a bit when the order does, so over 500 of them a changed key order shows, and over 2,000 it is
// certain for the changes tried. The pairs come from an LCG of this file's, exact in a float, and each runs 3 ticks,
// which is enough for the first sort to have been written into the state.
//
// The hash is a chain, so one run gives the hash after the first 500 pairs (all that the sanitizer builds run) and
// after 2,000. A pair costs the sanitizer builds only a few ms (the 500 take 1 to 4 s, the world's build included), so
// the split saves several seconds and no more: this suite's sanitizer run already takes 36 to 81 s of its 90 s target.
constexpr int kCheckedPairs = 500;
#ifdef KR_SANITIZE
constexpr int kOrderedPairs = kCheckedPairs;
#else
constexpr int kOrderedPairs = 2000;
#endif

struct PairOrdering {
    uint64_t atCheckedPairs = 0;
    uint64_t atEnd = 0;
};

[[nodiscard]] PairOrdering pairOrderingHashes()
{
    const HandlingDef h;
    const float ride = rideHeight(h);
    uint32_t lcg = 777;
    const auto next01 = [&lcg] {
        lcg = lcg * 1664525u + 1013904223u;
        return static_cast<float>(lcg >> 8) / 16777216.0f;
    };
    PairOrdering result;
    uint64_t hash = kFnvOffset;
    EventBuffer events;
    const KartInputs idle{};
    for (int pair = 0; pair < kOrderedPairs; ++pair) {
        const float lowerZ = -1.5f * next01();
        const float upperZ = 1.5f * next01();
        const float height = 0.5f * next01();
        const float higherYaw = kTwoPi * next01();
        const float lowerYaw = kTwoPi * next01();
        const std::size_t higherSeat = (pair & 1) != 0 ? 1 : 0;
        Simulation simulation(provingGroundsWorld(), h, 3);
        placeKart(simulation.state().karts[higherSeat], h, {kOpenX, ride + height, lowerZ}, higherYaw, 0.0f);
        placeKart(simulation.state().karts[1 - higherSeat], h, {kOpenX, ride, upperZ}, lowerYaw, 0.0f);
        for (int t = 0; t < 3; ++t) {
            events.clear();
            simulation.advance(idle, events);
            const uint64_t tickHash = hashM1World(simulation.state()); // M3: chained over the 3,448-byte prefix
            hash = kr::core::fnv1a64(std::as_bytes(std::span{&tickHash, 1}), hash);
        }
        if (pair + 1 == kCheckedPairs) {
            result.atCheckedPairs = hash;
        }
    }
    result.atEnd = hash;
    return result;
}

} // namespace

TEST_SUITE("sim/gates") {
TEST_CASE("the same inputs twice give the same world on every tick: open and deck, 20 entities")
{
    for (const Site site : {Site::Open, Site::Deck}) {
        INFO("site " << (site == Site::Open ? "open" : "deck"));
        const MixedScenarioRun first = kr::test::driveMixedScenario(site, kRunTicks, kFirePressEveryTicks, kSeed);
        const MixedScenarioRun second = kr::test::driveMixedScenario(site, kRunTicks, kFirePressEveryTicks, kSeed);
        REQUIRE(first.hashes.size() == static_cast<std::size_t>(kRunTicks));
        CHECK(first.tape == second.tape);
        CHECK(firstDifference(first.hashes, second.hashes) == -1);
        // Not vacuous: the karts move, so every tick's world is a new one.
        CHECK(distinct(first.hashes) == first.hashes.size());
        // The runs reach the entity phase, where the entity events of the fire taps come from.
        CHECK(first.eventsOfKind[static_cast<std::size_t>(EventKind::EntitySpawned)] > 0);
    }
}

TEST_CASE("a perturbed broadphase changes nothing about a run, though it changes the order the geometry is found in")
{
    // Two worlds of this case's own, asked the same questions by the same runs, so that their raw arrival orders can be
    // compared: the shared worlds have been asked other things by other cases. The deck comes first and alone, since
    // its karts meet the railings and the deck's several bodies, where the order a tree hands them over in can differ;
    // the open floor is one body's triangles, and may not show a different order at all.
    const std::shared_ptr<const PhysicsWorld> ordinary = buildProvingWorld(false);
    const std::shared_ptr<const PhysicsWorld> perturbed = buildProvingWorld(true);
    for (const Site site : {Site::Deck, Site::Open}) {
        INFO("site " << (site == Site::Open ? "open" : "deck"));
        const MixedScenarioRun recorded = kr::test::driveMixedScenario(site, kRunTicks, kFirePressEveryTicks, kSeed);
        CHECK(firstDifference(replayOn(ordinary, site, recorded.tape), recorded.hashes) == -1);
        CHECK(firstDifference(replayOn(perturbed, site, recorded.tape), recorded.hashes) == -1);
        if (site == Site::Deck) {
            // The gate can see a difference: the two trees did hand the deck run's hits over in different orders.
            CHECK(ordinary->rawArrivalOrderHash() != perturbed->rawArrivalOrderHash());
        }
    }
    CHECK(ordinary->ownerThreadViolations() == 0);
    CHECK(perturbed->ownerThreadViolations() == 0);
}

TEST_CASE("the dense patch under a perturbed broadphase: more than 48 hits per query, and the same hashes")
{
    const DenseRun ordinary = runDense(provingGroundsWorld());
    const DenseRun perturbed = runDense(sharedPerturbedWorld());
    REQUIRE(ordinary.hashes.size() == static_cast<std::size_t>(kDenseTicks));
    CHECK(firstDifference(ordinary.hashes, perturbed.hashes) == -1);
    // The cap is exercised: both karts really did land on the patch (their queries found hits beyond the 48 kept), and
    // the count is the same in both worlds because the dropped hits are the same ones.
    CHECK(ordinary.hitOverflow > 0);
    CHECK(perturbed.hitOverflow == ordinary.hitOverflow);
    CHECK(distinct(ordinary.hashes) > ordinary.hashes.size() / 2);
}

TEST_CASE("golden per-tick hashes: the recorded deck inputs reproduce the Linux-generated hashes (tracked under Wine)")
{
    // KR_WRITE_FIXTURES=1 regenerates both files from a live run of the scripted drivers, which is allowed only in the
    // task that owns them or for a deliberate arithmetic change (ADR-002). The comparison below then reads them back.
    const char* const write = std::getenv("KR_WRITE_FIXTURES");
    if (write != nullptr && std::string(write) == "1") {
        const MixedScenarioRun recorded =
            kr::test::driveMixedScenario(Site::Deck, kGoldenTicks, kFirePressEveryTicks, kSeed);
        writeFixtures(recorded.tape, recorded.hashes);
    }

    InputTape tape;
    {
        std::ifstream in(fixturePath("sim-deck-600.inputs"), std::ios::binary);
        REQUIRE_MESSAGE(in.is_open(), "cannot open the golden fixture sim-deck-600.inputs");
        const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        tape = decodeInputs(bytes);
    }
    const std::vector<uint64_t> golden = readHashes(fixturePath("sim-deck-600.hashes"));
    REQUIRE(golden.size() == static_cast<std::size_t>(kGoldenTicks));
    CHECK(distinct(golden) == golden.size());

    tape.resize(static_cast<std::size_t>(kRunTicks));
    // M3: hashed over M1's 3,448-byte prefix, with the match block required to be zero (D2), so the file is M1's.
    const std::vector<uint64_t> replayed = replayOn(provingGroundsWorld(), Site::Deck, tape, hashM1World);
    const std::vector<uint64_t> expected(golden.begin(), golden.begin() + kRunTicks);
    const int mismatch = firstDifference(replayed, expected);
    INFO("the golden is the hash after each tick, so line N is the world at the start of tick N + 1");
#ifdef _WIN32
    // Tracked, not gated (ADR-002): Windows under Wine reports a difference from the Linux-generated hashes.
    WARN_MESSAGE(mismatch == -1, "TRACKED linux-vs-wine sim hash: first mismatch at tick " << mismatch);
#else
    CHECK_MESSAGE(mismatch == -1, "first mismatch at tick " << mismatch);
#endif
}

TEST_CASE("golden: the order a pair of karts is sorted in is pinned by the hashes of resting pairs (tracked)")
{
    // Generated once, natively, by this case's own computation: the constants are what the pairs hash to on Linux. A
    // changed key order in phase 4 moves them; so does any deliberate change to the arithmetic (ADR-002), and then the
    // new values are the ones printed below.
    constexpr uint64_t kExpectedAtCheckedPairs = 0x1b877ee7e5295bd1ULL;
    constexpr uint64_t kExpectedAtEnd = 0x89e071581a228693ULL;
    const PairOrdering computed = pairOrderingHashes();
    INFO("computed here: after " << kCheckedPairs << " pairs " << hex16(computed.atCheckedPairs) << ", after "
                                 << kOrderedPairs << " pairs " << hex16(computed.atEnd));
    const bool same = computed.atCheckedPairs == kExpectedAtCheckedPairs &&
                      (kOrderedPairs == kCheckedPairs || computed.atEnd == kExpectedAtEnd);
#ifdef _WIN32
    WARN_MESSAGE(same, "TRACKED linux-vs-wine sim hash: pair ordering differs from the Linux hashes");
#else
    CHECK(same);
#endif
}
} // TEST_SUITE("sim/gates")
