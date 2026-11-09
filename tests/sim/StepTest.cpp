// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The phase-major step and the Simulation facade (Task 16, ADR-003 and ADR-004): the join of the phases into one
// deterministic tick, with the quantisation that the server and a client both apply at snapshot ticks. The cases that
// need exact numbers use a scripted sweeper or a small arena of their own; the ones about determinism run the mixed
// scenario on the proving grounds.
#include "sim/Step.hpp"

#include "core/FpEnv.hpp"
#include "core/Log.hpp"
#include "core/MathUtil.hpp"
#include "core/Quat.hpp"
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
#include "sim/tools/ScriptedDriver.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/EntityCollision.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"
#include "support/MathTestSupport.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>
#include <xmmintrin.h>

using namespace kr::sim;
using kr::core::kHalfPi;
using kr::core::Quat;
using kr::core::ScopedSimFpState;
using kr::core::Vec3;
using kr::test::driveMixedScenario;
using kr::test::freeSweep;
using kr::test::kCleanMxcsr;
using kr::test::kHostileMxcsr;
using kr::test::MixedScenarioReplay;
using kr::test::MixedScenarioRun;
using kr::test::mxcsrSettings;
using kr::test::onThreadWithMxcsr;
using kr::test::provingGroundsWorld;
using kr::test::replayMixedScenario;
using kr::test::sameBits;
using kr::test::ScriptedSweeper;
using kr::test::setUpMixedScenario;
using kr::test::wallSweep;
using namespace kr::sim::proving;

namespace {

using Inputs = kr::test::KartInputs;
using InputTape = kr::test::InputTape;

constexpr uint64_t kSeed = 9;

[[nodiscard]] Inputs fullThrottle()
{
    Inputs inputs{};
    for (InputCmd& cmd : inputs) {
        cmd.throttle = 127;
    }
    return inputs;
}

// A square floor `half` m from its centre, its top face at y = 0, with spawns for seats 3 and 7 off the middle.
ArenaDef floorArena(float half)
{
    ArenaDef arena;
    arena.name = "step test floor";
    arena.parts.emplace_back(BoxPart{{0.0f, -1.0f, 0.0f}, {half, 1.0f, half}});
    arena.spawns[3] = {{2.0f, 0.0f, -3.0f}, 0.7f};
    arena.spawns[7] = {{-4.0f, 0.0f, 1.5f}, -1.2f};
    return arena;
}

[[nodiscard]] bool isZeroKart(const KartState& k)
{
    KartState zero;
    clearKart(zero);
    return std::memcmp(&k, &zero, sizeof k) == 0;
}

#ifdef NDEBUG
// A LogSink is a plain function pointer, so the sink collects into this.
std::vector<std::string> errorsLogged;

void collectErrors(kr::core::LogLevel level, std::string_view message)
{
    if (level == kr::core::LogLevel::Error) {
        errorsLogged.emplace_back(message);
    }
}
#endif

} // namespace

TEST_SUITE("sim/step") {
TEST_CASE("a fresh Simulation starts canonical")
{
    const Simulation sim(provingGroundsWorld(), HandlingDef{}, kSeed);
    std::array<uint8_t, kSerializedWorldBytes> fresh{};
    std::array<uint8_t, kSerializedWorldBytes> empty{};
    serializeWorld(sim.state(), fresh);
    serializeWorld(emptyWorld(kSeed), empty);
    CHECK(fresh == empty);
    CHECK(sim.state().tick == 0);
    CHECK(sim.physics() != nullptr);
}

TEST_CASE("a lone kart on flat ground matches the drive phase alone, bitwise")
{
    const ScopedSimFpState fpState;
    const std::shared_ptr<const PhysicsWorld> world = provingGroundsWorld();
    const HandlingDef h;
    const Vec3 start{kOpenX, rideHeight(h), 0.0f};
    Simulation sim(world, h, kSeed);
    placeKart(sim.state().karts[0], h, start, 0.0f, 0.0f);
    KartState driveOnly;
    placeKart(driveOnly, h, start, 0.0f, 0.0f);
    KartScratch scratch;
    StepDiagnostics diag;
    Inputs inputs{};
    inputs[0].throttle = 127; // seat 0's input, and nobody else's
    EventBuffer events;

    for (int tick = 0; tick < 120; ++tick) {
        driveKart(*world, h, driveOnly, inputs[0], scratch, diag);
        driveOnly.position += scratch.displacement;
        sim.step(inputs, events);
        const KartState& kart = sim.state().karts[0];
        if (hashKart(kart) != hashKart(driveOnly) || !sameBits(kart.position, driveOnly.position) ||
            !sameBits(kart.velocity, driveOnly.velocity) ||
            !kr::test::sameComponents(kart.orientation, driveOnly.orientation)) {
            FAIL("the step differs from the drive phase at tick " << tick);
        }
    }
    CHECK(kr::test::planarSpeed(sim.state().karts[0]) > 15.0f); // it really drove
    CHECK(sim.state().tick == 120);
    CHECK(events.count == 0);
}

TEST_CASE("hostile MXCSR changes nothing")
{
    // The inputs are recorded on this thread, which must be clean. The driver never runs under the hostile MXCSR: it
    // is the simulation that is shown the hostile state, with the same inputs.
    REQUIRE(mxcsrSettings() == kCleanMxcsr);
    const MixedScenarioRun recorded = driveMixedScenario(Site::Deck, 300, 0, kSeed);
    REQUIRE(recorded.tape.size() == 300);

    const MixedScenarioReplay normal = replayMixedScenario(recorded.tape, Site::Deck, kSeed);
    const MixedScenarioReplay hostile =
        onThreadWithMxcsr(kHostileMxcsr, [&] { return replayMixedScenario(recorded.tape, Site::Deck, kSeed); });

    CHECK(normal.startedCanonical);
    CHECK(hostile.startedCanonical); // the constructor too
    CHECK(normal.hashes == recorded.hashes);
    CHECK(hostile.hashes == recorded.hashes);
    // step on its own pins the state too, not only advance
    const InputTape first60(recorded.tape.begin(), recorded.tape.begin() + 60);
    const MixedScenarioReplay hostileStep =
        onThreadWithMxcsr(kHostileMxcsr, [&] { return replayMixedScenario(first60, Site::Deck, kSeed, true); });
    CHECK(std::ranges::equal(hostileStep.hashes, std::span(recorded.hashes).first(60)));
    CHECK(hostileStep.mxcsrKept);
    CHECK(hostile.q == normal.q); // quantizeNow and restore too
    CHECK(hostile.restoredHash == normal.restoredHash);
    CHECK(normal.q.tick == 300);
    CHECK(normal.mxcsrKept);
    CHECK(hostile.mxcsrKept);
    // The run is not trivial: the world changed.
    CHECK(recorded.hashes.front() != recorded.hashes.back());
}

TEST_CASE("advance is step plus one quantisation on every even tick")
{
    const MixedScenarioRun recorded = driveMixedScenario(Site::Open, 120, 20, kSeed);
    Simulation manual(provingGroundsWorld(), HandlingDef{}, kSeed);
    setUpMixedScenario(manual, Site::Open);
    EventBuffer events;
    for (std::size_t t = 0; t < recorded.tape.size(); ++t) {
        if (manual.state().tick % 2 == 0) {
            applyQuantization(manual.state());
        }
        events.clear();
        manual.step(recorded.tape[t], events);
        if (hashWorld(manual.state()) != recorded.hashes[t]) {
            FAIL("advance and step + applyQuantization differ at tick " << t);
        }
    }
}

TEST_CASE("quantise once per snapshot tick: quantizeNow and restore each mark theirs, even at yaw 90 degrees")
{
    const std::shared_ptr<const PhysicsWorld> world = provingGroundsWorld();
    const HandlingDef h;
    WorldState w = emptyWorld(kSeed);
    w.tick = 60;
    placeKart(w.karts[0], h, {kOpenX, rideHeight(h), 0.0f}, kHalfPi, 0.0f);
    placeKart(w.karts[1], h, {kOpenX + 12.0f, rideHeight(h), 4.0f}, 0.3f, 9.0f);
    const QuantizedWorld q = quantize(w);
    WorldState decoded;
    dequantize(q, decoded);
    // The hazard is live in this state: quantising what was decoded gives kart 0 another code.
    REQUIRE(quantize(decoded).karts[0] != q.karts[0]);

    Simulation server(world, h, kSeed);
    server.state() = w;
    CHECK(server.quantizeNow() == q);
    CHECK(hashWorld(server.state()) == hashWorld(decoded));
    static_cast<void>(server.quantizeNow()); // the tick is marked: a second call applies nothing
    CHECK(hashWorld(server.state()) == hashWorld(decoded));
    Simulation client(world, h, kSeed);
    client.restore(q);
    CHECK(hashWorld(client.state()) == hashWorld(decoded));
    Simulation reference(world, h, kSeed); // the same state, stepped with no quantisation at all
    reference.state() = decoded;
    Simulation twice(world, h, kSeed); // what a second quantisation would have done
    twice.state() = decoded;
    applyQuantization(twice.state());

    Inputs inputs{};
    inputs[0].throttle = 127;
    EventBuffer events;
    server.advance(inputs, events);
    client.advance(inputs, events);
    reference.step(inputs, events);
    twice.step(inputs, events);
    CHECK(hashWorld(server.state()) == hashWorld(reference.state()));
    CHECK(hashWorld(client.state()) == hashWorld(reference.state()));
    CHECK(hashWorld(twice.state()) != hashWorld(reference.state()));
}

TEST_CASE("events are canonical: spawns, bumps and evictions all occur, every tick in ascending order")
{
    const MixedScenarioRun run = driveMixedScenario(Site::Open, 600, 30, kSeed);
    CHECK(run.eventsOfKind[static_cast<std::size_t>(EventKind::EntitySpawned)] > 0);
    CHECK(run.eventsOfKind[static_cast<std::size_t>(EventKind::KartBump)] > 0);
    // The scenario's bouncers count towards each owner's cap of 4 projectiles, so the presses of seats 0 to 3 evict.
    CHECK(run.eventsOfKind[static_cast<std::size_t>(EventKind::EntityEvicted)] > 0);
    CHECK(run.everySortedAndStamped);
    CHECK(run.dropped == 0);
    CHECK(run.farthestFromCentre < 40.0f); // the herding loop closes with the fire on too
}

TEST_CASE("the scripted drivers' herding closes: every kart stays near the site's centre over 600 ticks")
{
    // A kart turns back at 14 m (Open) or 20 m (Deck) from the centre, and its turn takes 10 to 13 m at speed, so the
    // run reaches 33 m on the open floor and 37 m on the deck. A loop that did not close would be hundreds of metres
    // out by now (20 m/s for 10 s). The events case above checks the open floor, with the fire on.
    CHECK(driveMixedScenario(Site::Deck, 600, 0, kSeed).farthestFromCentre < 40.0f);
}

TEST_CASE("phase-major: swapping two karts' seats changes nothing about either of them")
{
    struct Trace {
        std::vector<std::array<uint64_t, 2>> hashes; // the left kart's and the right kart's
        bool bumped = false;
        uint32_t tunnelFixes = 0; // summed over the run
    };
    const HandlingDef h;
    // A head-on pair at 12 m/s, 12 m apart and 0.25 m off line, in the seats named.
    const auto headOn = [&](std::size_t left, std::size_t right) {
        Simulation sim(provingGroundsWorld(), h, kSeed);
        placeKart(sim.state().karts[left], h, {kOpenX - 6.0f, rideHeight(h), 0.0f}, kHalfPi, 12.0f);
        placeKart(sim.state().karts[right], h, {kOpenX + 6.0f, rideHeight(h), 0.25f}, -kHalfPi, 12.0f);
        const Inputs inputs = fullThrottle();
        EventBuffer events;
        StepDiagnostics diag;
        Trace trace;
        for (int t = 0; t < 90; ++t) {
            events.clear();
            sim.step(inputs, events, &diag);
            trace.tunnelFixes += diag.tunnelFixes;
            trace.hashes.push_back({hashKart(sim.state().karts[left]), hashKart(sim.state().karts[right])});
            for (const SimEvent& e : events.view()) {
                trace.bumped = trace.bumped || (e.kind == EventKind::KartBump && e.seatA == 0 && e.seatB == 1);
            }
        }
        return trace;
    };
    const Trace straight = headOn(0, 1);
    const Trace swapped = headOn(1, 0);
    CHECK(straight.bumped); // they did meet, and the bump names the lower seat first
    CHECK(swapped.bumped);
    CHECK(straight.hashes == swapped.hashes);
    // The pair phase was given each kart's start of the tick: the swept contact ran, at the tick the pair met.
    CHECK(straight.tunnelFixes > 0);
    CHECK(swapped.tunnelFixes == straight.tunnelFixes);
}

TEST_CASE("a pair that crosses within one tick is separated by the swept contact, not left on each other's side")
{
    const HandlingDef h;
    struct Crossing {
        uint32_t tunnelFixes = 0;
        float leftX = 0.0f, rightX = 0.0f;
        int bumps = 0;
    };
    // In the air at y = 10, both facing +z and 1 m apart in x, closing at 50 m/s each: the drive clamps that to 40, so
    // the gap of 1 m is crossed in one tick (1.33 m) and the end positions alone put each kart on the other's side.
    const auto crossing = [&](std::size_t left, std::size_t right) {
        Simulation sim(provingGroundsWorld(), h, kSeed);
        placeKart(sim.state().karts[left], h, {kOpenX, 10.0f, 0.0f}, 0.0f, 0.0f);
        placeKart(sim.state().karts[right], h, {kOpenX + 1.0f, 10.0f, 0.0f}, 0.0f, 0.0f);
        sim.state().karts[left].velocity = {50.0f, 0.0f, 0.0f};
        sim.state().karts[right].velocity = {-50.0f, 0.0f, 0.0f};
        StepDiagnostics diag;
        EventBuffer events;
        sim.step(Inputs{}, events, &diag);
        Crossing c;
        c.tunnelFixes = diag.tunnelFixes;
        c.leftX = sim.state().karts[left].position.x;
        c.rightX = sim.state().karts[right].position.x;
        c.bumps = static_cast<int>(
            std::ranges::count_if(events.view(), [](const SimEvent& e) { return e.kind == EventKind::KartBump; }));
        return c;
    };
    const Crossing straight = crossing(0, 1);
    const Crossing swapped = crossing(1, 0);
    for (const Crossing& c : {straight, swapped}) {
        CHECK(c.tunnelFixes == 1);
        CHECK(c.leftX < c.rightX); // they did not pass through each other
        CHECK(c.bumps == 1);
    }
}

TEST_CASE("a kart driven off the floor's edge is re-placed at its seat's spawn when it passes y = -100 m")
{
    const HandlingDef h;
    const ArenaDef arena = floorArena(10.0f);
    Simulation sim(arena, h, kSeed);
    // Two karts leave the floor over its +z edge, on different ticks.
    struct Faller {
        std::size_t seat;
        Vec3 start;
        KartState expected; // what the re-placement leaves: the spawn pose, at rest, a fresh kart
        int replacedAt = -1;
        float yBefore = 0.0f;
    };
    std::array<Faller, 2> fallers = {Faller{3, {0.0f, rideHeight(h), 7.0f}, {}},
                                     Faller{7, {-5.0f, rideHeight(h), 4.0f}, {}}};
    Inputs inputs{};
    for (Faller& f : fallers) {
        placeKart(sim.state().karts[f.seat], h, f.start, 0.0f, 10.0f);
        placeAtSpawn(f.expected, h, arena.spawns[f.seat]);
        inputs[f.seat].throttle = 127;
    }
    EventBuffer events;
    for (int t = 0; t < 800; ++t) {
        for (Faller& f : fallers) {
            f.yBefore = f.replacedAt < 0 ? sim.state().karts[f.seat].position.y : f.yBefore;
        }
        events.clear();
        sim.step(inputs, events);
        CHECK(events.count == 0); // no wreck, no event
        for (Faller& f : fallers) {
            if (f.replacedAt < 0 && hashKart(sim.state().karts[f.seat]) == hashKart(f.expected)) {
                f.replacedAt = t;
                inputs[f.seat].throttle = 0; // it stays where it was put
            }
        }
    }
    CHECK(fallers[0].replacedAt != fallers[1].replacedAt);
    for (const Faller& f : fallers) {
        REQUIRE(f.replacedAt >= 0);
        // On the tick that passes -100 m: the tick before was above it, and one fall step is under 40 m/s * dt.
        CHECK(f.yBefore >= kEntityKillHeight);
        CHECK(f.yBefore < kEntityKillHeight + h.maxFallSpeed * kDt + 1e-3f);
        const KartState& kart = sim.state().karts[f.seat];
        CHECK(kart.life == LifeState::Driving);
        CHECK(kart.health == kMaxHealth);
        CHECK(kart.respawnTicks == 0);
        // And it stayed on the floor it was placed on, at rest.
        CHECK(kr::test::nearlyEqual(kart.position, f.expected.position, 0.02f));
    }
    for (const std::size_t seat : {0, 1, 2, 4, 5, 6}) {
        CHECK(isZeroKart(sim.state().karts[seat])); // the other seats are untouched
    }
}

TEST_CASE("the kill height is a strict less-than, and one constant")
{
    const HandlingDef h;
    const std::shared_ptr<const PhysicsWorld> world = provingGroundsWorld();
    const Vec3 spawn = world->spawns()[0].ground;
    // The arena answers that the kart ended at exactly height y.
    const auto endsAt = [&](float y) {
        const ScriptedSweeper sweeper([y](Vec3 from, Vec3) { return freeSweep({from.x, y, from.z}, {}); });
        WorldState w = emptyWorld(kSeed);
        placeKart(w.karts[0], h, {kOpenX, rideHeight(h), 0.0f}, 0.0f, 0.0f);
        EventBuffer events;
        stepWorld(StepContext{*world, h, sweeper}, w, Inputs{}, events);
        return w.karts[0];
    };
    CHECK(endsAt(kEntityKillHeight).position.y == kEntityKillHeight); // at -100 m: not below it
    const float below = std::nextafter(kEntityKillHeight, -1000.0f);
    CHECK(sameBits(endsAt(below).position, spawn + Vec3{0.0f, rideHeight(h), 0.0f}));
}

TEST_CASE("a wall hit sets wallTicks and kWallContact, and the next tick without one clears both")
{
    const HandlingDef h;
    // The wall is there on ticks 0, 1 and 3, and not on tick 2.
    int tick = 0;
    const ScriptedSweeper sweeper(
        [&tick](Vec3 from, Vec3 displacement) { return tick == 2 ? freeSweep(from, displacement) : wallSweep(from); });
    Simulation sim(provingGroundsWorld(), h, kSeed);
    sim.setSweeper(&sweeper);
    placeKart(sim.state().karts[0], h, {kOpenX, rideHeight(h), 0.0f}, kr::core::kPi, 8.0f); // heading to -z
    const std::array<uint16_t, 4> wallTicks = {1, 2, 0, 1};
    const std::array<bool, 4> inContact = {true, true, false, true};
    EventBuffer events;
    for (; tick < 4; ++tick) {
        // The wall's response pushes the kart off it, and a kart moving away does not touch it, so each tick the kart
        // is pressed into the wall again.
        sim.state().karts[0].velocity = {0.0f, 0.0f, -8.0f};
        sim.step(Inputs{}, events);
        const KartState& kart = sim.state().karts[0];
        CHECK(kart.wallTicks == wallTicks[static_cast<std::size_t>(tick)]);
        CHECK(((kart.flags & kWallContact) != 0) == inContact[static_cast<std::size_t>(tick)]);
    }
}

TEST_CASE("timers count down once per tick and stop at 0, as do the pair cooldowns")
{
    const HandlingDef h;
    Simulation sim(provingGroundsWorld(), h, kSeed);
    const std::array<std::size_t, 2> seats = {0, 7};
    for (const std::size_t seat : seats) {
        KartState& kart = sim.state().karts[seat];
        placeKart(kart, h, {kOpenX + 10.0f * static_cast<float>(seat), rideHeight(h), 0.0f}, 0.0f, 0.0f);
        kart.boostTicks = kart.landingTicks = kart.stunTicks = kart.freezeTicks = kart.invulnTicks =
            kart.weaponCooldown = 3;
    }
    sim.state().pairCooldown[0][1] = sim.state().pairCooldown[1][0] = 3;
    sim.state().pairCooldown[6][7] = sim.state().pairCooldown[7][6] = 3;
    EventBuffer events;
    for (uint16_t t = 1; t <= 5; ++t) {
        sim.step(Inputs{}, events);
        const uint16_t left = t < 3 ? static_cast<uint16_t>(3 - t) : uint16_t{0};
        for (const std::size_t seat : seats) {
            const KartState& k = sim.state().karts[seat];
            CHECK(k.boostTicks == left);
            CHECK(k.landingTicks == left);
            CHECK(k.stunTicks == left);
            CHECK(k.freezeTicks == left);
            CHECK(k.invulnTicks == left);
            CHECK(k.weaponCooldown == left);
        }
        CHECK(sim.state().pairCooldown[0][1] == left);
        CHECK(sim.state().pairCooldown[1][0] == left);
        CHECK(sim.state().pairCooldown[6][7] == left);
        CHECK(sim.state().pairCooldown[7][6] == left);
    }
}

TEST_CASE("airTicks counts the ticks with no wheel down, and saturates at 65535")
{
    const HandlingDef h;
    Simulation sim(provingGroundsWorld(), h, kSeed);
    placeKart(sim.state().karts[0], h, {kOpenX, 60.0f, 0.0f}, 0.0f, 0.0f);
    placeKart(sim.state().karts[1], h, {kOpenX + 10.0f, 60.0f, 0.0f}, 0.0f, 0.0f);
    sim.state().karts[1].airTicks = 65534;
    EventBuffer events;
    for (uint16_t t = 1; t <= 3; ++t) {
        sim.step(Inputs{}, events);
        CHECK(sim.state().karts[0].airTicks == t);
        CHECK(sim.state().karts[0].flags == 0);
        CHECK(sim.state().karts[1].airTicks == std::min<uint32_t>(65534u + t, 65535u));
    }
}

TEST_CASE("airTicks reads the wheel bits: one wheel on the ground is not the air")
{
    const HandlingDef h;
    // A platform from (0, 0) to (5, 5): the kart's front right wheel is over its corner, the other three are off it.
    ArenaDef arena;
    arena.parts.emplace_back(BoxPart{{2.5f, -1.0f, 2.5f}, {2.5f, 1.0f, 2.5f}});
    Simulation sim(arena, h, kSeed);
    placeKart(sim.state().karts[0], h, {-0.2f, rideHeight(h), -0.5f}, 0.0f, 0.0f);
    sim.state().karts[0].airTicks = 7;
    EventBuffer events;
    sim.step(Inputs{}, events);
    const KartState& kart = sim.state().karts[0];
    CHECK(std::popcount(static_cast<unsigned>(kart.flags & 0xF)) == 1);
    CHECK((kart.flags & kGrounded) == 0);
    CHECK(kart.airTicks == 0);
}

TEST_CASE("the step's diagnostics hold this tick's counters, not a running total")
{
    const HandlingDef h;
    Simulation sim(provingGroundsWorld(), h, kSeed);
    placeKart(sim.state().karts[0], h, {kOpenX, rideHeight(h), 0.0f}, 0.0f, 0.0f);
    EventBuffer events;
    StepDiagnostics diag;
    diag.kartContacts = diag.bumps = diag.tunnelFixes = diag.hitOverflow = 7;
    diag.maxPairPenetrationAfter = 7.0f;
    sim.step(Inputs{}, events, &diag);
    CHECK(diag.kartContacts == 0);
    CHECK(diag.bumps == 0);
    CHECK(diag.tunnelFixes == 0);
    CHECK(diag.hitOverflow == 0);
    CHECK(diag.maxPairPenetrationAfter == 0.0f);

    // Two karts that overlap give the same counters on every tick they do, rather than adding up.
    placeKart(sim.state().karts[1], h, {kOpenX + 0.5f, rideHeight(h), 0.0f}, 0.0f, 0.0f);
    sim.step(Inputs{}, events, &diag);
    const uint32_t contacts = diag.kartContacts;
    CHECK(contacts > 0);
    diag.kartContacts = 100;
    sim.step(Inputs{}, events, &diag);
    CHECK(diag.kartContacts < 100);
}

TEST_CASE("only live karts take part: an empty seat stays zero bytes, a wrecked kart stays as it was")
{
    const HandlingDef h;
    Simulation sim(provingGroundsWorld(), h, kSeed);
    placeKart(sim.state().karts[0], h, {kOpenX, rideHeight(h), 0.0f}, 0.0f, 0.0f);
    placeKart(sim.state().karts[1], h, {kOpenX + 3.0f, rideHeight(h), 0.0f}, 0.0f, 0.0f);
    sim.state().karts[1].life = LifeState::Wrecked;
    const KartState wrecked = sim.state().karts[1];
    Inputs inputs = fullThrottle();
    for (InputCmd& cmd : inputs) {
        cmd.buttons = kFireHeld | kFirePressed;
    }
    EventBuffer events;
    for (int t = 0; t < 10; ++t) {
        events.clear();
        sim.step(inputs, events);
    }
    for (std::size_t seat = 2; seat < kMaxKarts; ++seat) {
        CHECK(isZeroKart(sim.state().karts[seat]));
    }
    CHECK(std::memcmp(&sim.state().karts[1], &wrecked, sizeof wrecked) == 0);
    CHECK(sim.state().karts[0].position.z > 0.2f); // the live one drove: 0.32 m in 10 ticks from rest
    CHECK(sim.state().entityCount > 0);
    for (std::size_t i = 0; i < sim.state().entityCount; ++i) {
        CHECK(sim.state().entities[i].ownerSeat == 0); // only the live kart fired
    }
}

TEST_CASE("a rocket is stepped in the tick it is fired: fired at tick 0, it despawns at tick 179")
{
    const HandlingDef h;
    Simulation sim(provingGroundsWorld(), h, kSeed);
    // Seat 0 of the open grid faces +z along an empty stretch of floor and air.
    placeAtSpawn(sim.state().karts[0], h, provingGroundsWorld()->spawns()[0]);
    sim.state().karts[0].orientation = yawRotation(0.0f);
    Inputs inputs{};
    EventBuffer events;
    std::vector<SimEvent> seen;
    for (int t = 0; t < 185; ++t) {
        inputs[0].buttons = t == 0 ? static_cast<uint8_t>(kFireHeld | kFirePressed) : uint8_t{0};
        events.clear();
        sim.step(inputs, events);
        seen.insert(seen.end(), events.view().begin(), events.view().end());
    }
    REQUIRE(seen.size() == 2);
    CHECK(seen[0].kind == EventKind::EntitySpawned);
    CHECK(seen[0].tick == 0);
    CHECK(seen[1].kind == EventKind::EntityDespawned);
    CHECK(seen[1].tick == 179);
    CHECK(sim.state().entityCount == 0);
}

TEST_CASE("the bumps of phase 4 are pushed before phase 5's events, so an overflow drops the entity events")
{
    const HandlingDef h;
    Simulation sim(provingGroundsWorld(), h, kSeed);
    // Two karts closing head-on at 20 m/s and already overlapping, so that they bump; a third one fires.
    placeKart(sim.state().karts[0], h, {kOpenX, rideHeight(h), 0.0f}, kHalfPi, 10.0f);
    placeKart(sim.state().karts[1], h, {kOpenX + 0.8f, rideHeight(h), 0.0f}, -kHalfPi, 10.0f);
    placeKart(sim.state().karts[2], h, {kOpenX, rideHeight(h), 30.0f}, 0.0f, 0.0f);
    Inputs inputs{};
    inputs[2].buttons = kFireHeld | kFirePressed;
    EventBuffer events;
    for (uint32_t i = 1; i < kMaxEventsPerTick; ++i) { // 31 of the buffer's 32 places are taken
        events.push(SimEvent{.tick = 0, .kind = EventKind::EntityDespawned, .seatA = 7, .entity = i});
    }
    StepDiagnostics diag;
    sim.step(inputs, events, &diag);

    REQUIRE(diag.bumps == 1);
    CHECK(events.count == kMaxEventsPerTick);
    CHECK(std::ranges::count_if(events.view(), [](const SimEvent& e) { return e.kind == EventKind::KartBump; }) == 1);
    CHECK(std::ranges::count_if(events.view(), [](const SimEvent& e) { return e.kind == EventKind::EntitySpawned; }) ==
          0);
    CHECK(events.dropped == 1);          // the rocket's spawn
    CHECK(sim.state().entityCount == 1); // it was fired all the same
}

TEST_CASE("a kart that crosses the kill height while it fires: the rocket is spawned and gone in that tick")
{
    const HandlingDef h;
    Simulation sim(provingGroundsWorld(), h, kSeed);
    // Falling at 20 m/s from just above -100 m, over nothing: the drive ends the tick below it. Phase 5 runs before
    // the re-placement, so the rocket is fired from the kart where it fell, and its own step kills it at once.
    placeKart(sim.state().karts[0], h, {kOpenX, -99.9f, 0.0f}, 0.0f, 0.0f);
    sim.state().karts[0].velocity = {0.0f, -20.0f, 0.0f};
    Inputs inputs{};
    inputs[0].buttons = kFireHeld | kFirePressed;
    EventBuffer events;
    sim.step(inputs, events);

    const auto count = [&](EventKind kind) {
        return std::ranges::count_if(events.view(),
                                     [kind](const SimEvent& e) { return e.kind == kind && e.tick == 0; });
    };
    CHECK(count(EventKind::EntitySpawned) == 1);
    CHECK(count(EventKind::EntityDespawned) == 1);
    CHECK(sim.state().entityCount == 0);
    KartState expected; // and the kart itself went back to its spawn at the end of the tick
    placeAtSpawn(expected, h, provingGroundsWorld()->spawns()[0]);
    CHECK(hashKart(sim.state().karts[0]) == hashKart(expected));
}

#ifdef NDEBUG
// The release path of a bug: quantizeNow's assert is compiled out here (in a debug build it aborts, so there is no case
// for it). The state is left alone, an error is logged, and the q that comes back is that of the state as it was, which
// is not what a client decoding it would then hold: a snapshot built from it would mismatch.
TEST_CASE("quantizeNow at an odd tick applies nothing, logs an error, and returns the quantisation of the old state")
{
    const HandlingDef h;
    Simulation sim(provingGroundsWorld(), h, kSeed);
    placeKart(sim.state().karts[0], h, {kOpenX + 0.00037f, rideHeight(h), 0.00021f}, 0.123456f, 3.3333f);
    sim.state().tick = 1;
    const WorldState before = sim.state();

    errorsLogged.clear();
    kr::core::setLogSink(&collectErrors);
    const QuantizedWorld q = sim.quantizeNow();
    kr::core::setLogSink(nullptr);

    CHECK(hashWorld(sim.state()) == hashWorld(before));
    CHECK(q == quantize(before));
    CHECK(q.tick == 1);
    CHECK(errorsLogged.size() == 1);
    WorldState decoded;
    dequantize(q, decoded);
    CHECK(hashWorld(decoded) != hashWorld(before)); // the hazard: this q is not the state the server goes on from
}
#endif

TEST_CASE("setSweeper replaces the arena's sweeper, and nullptr brings it back")
{
    const HandlingDef h;
    // A sweeper that sends the kart 5 m along z, whatever is in the way.
    const ScriptedSweeper jump([](Vec3 from, Vec3) { return freeSweep(from, {0.0f, 0.0f, 5.0f}); });
    Simulation sim(provingGroundsWorld(), h, kSeed);
    placeKart(sim.state().karts[0], h, {kOpenX, rideHeight(h), 0.0f}, 0.0f, 0.0f);
    EventBuffer events;
    sim.setSweeper(&jump);
    sim.step(Inputs{}, events);
    CHECK(jump.calls() == 1);
    CHECK(sim.state().karts[0].position.z == 5.0f);
    sim.setSweeper(nullptr);
    sim.step(Inputs{}, events);
    CHECK(jump.calls() == 1);
    CHECK(sim.state().karts[0].position.z < 5.1f); // the arena's sweeper moves it by a few centimetres at most
}

TEST_CASE("the Simulation keeps its physics world alive")
{
    const HandlingDef h;
    std::unique_ptr<Simulation> sim;
    {
        const auto world = std::make_shared<const PhysicsWorld>(floorArena(10.0f), h);
        sim = std::make_unique<Simulation>(world, h, kSeed);
    } // the last other reference is gone
    placeKart(sim->state().karts[0], h, {0.0f, rideHeight(h), 0.0f}, 0.0f, 3.0f);
    EventBuffer events;
    for (int t = 0; t < 10; ++t) {
        sim->step(fullThrottle(), events);
    }
    CHECK(sim->state().karts[0].position.z > 0.1f);
    CHECK(sim->physics() != nullptr);
}

TEST_CASE("placeAtSpawn puts a kart on its spawn at rest, whatever the MXCSR")
{
    const HandlingDef h;
    // Spawn heights whose sum with the ride height is inexact, so that the rounding mode would show. They are made
    // here, before any thread is hostile: it is placeAtSpawn that is tested, not the spawns' arithmetic.
    std::vector<SpawnPoint> spawns;
    for (int k = 1; k <= 16; ++k) {
        spawns.push_back({{-30.5f, 0.137f * static_cast<float>(k) + 0.003f, 12.0f}, 2.1f});
    }
    const auto placeAll = [&] {
        std::vector<uint64_t> hashes;
        for (const SpawnPoint& spawn : spawns) {
            KartState kart;
            clearKart(kart);
            kart.position = {99.0f, 99.0f, 99.0f};
            kart.velocity = {5.0f, 5.0f, 5.0f};
            kart.boostTicks = 40;
            placeAtSpawn(kart, h, spawn);
            hashes.push_back(hashKart(kart));
        }
        return hashes;
    };
    const ScopedSimFpState fpState;
    std::vector<uint64_t> expected; // placeKart on the same pose, made by hand
    for (const SpawnPoint& spawn : spawns) {
        KartState kart;
        placeKart(kart, h, spawn.ground + Vec3{0.0f, rideHeight(h), 0.0f}, spawn.yawRad, 0.0f);
        expected.push_back(hashKart(kart));
    }
    CHECK(placeAll() == expected);
    CHECK(onThreadWithMxcsr(kHostileMxcsr, placeAll) == expected);
}
} // TEST_SUITE("sim/step")
