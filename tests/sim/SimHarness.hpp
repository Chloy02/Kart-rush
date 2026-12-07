// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the simulation's tests share (Task 16): the proving grounds' physics world, built once per thread, two
// measurements that only a test makes, the plumbing for running code under another thread's MXCSR, a sweeper that the
// test scripts, and a run of the mixed scenario under the scripted drivers. A test includes it as "sim/SimHarness.hpp".
// It is test-only, so the measurements use libm, which the product's kr_sim may not; their names carry that, so they
// never clash with the product's own kr::sim::tiltDeg (which uses det:: maths).
//
// No TEST_CASE lives here (see MathTestSupport.hpp: each ctest test runs one file's cases).
#pragma once

#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/Phases.hpp"
#include "sim/Quantization.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/StateCodec.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/tools/MixedScenario.hpp"
#include "sim/tools/ScriptedDriver.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>
#include <xmmintrin.h>

namespace kr::test {

// The proving grounds with the default handling, built the first time a thread asks and shared by every case on it. A
// PhysicsWorld belongs to the thread that built it, so the world is thread-local: a case that runs the simulation on
// a second thread gets a world of its own there, and builds it under that thread's floating-point state, which is the
// point of the hostile-MXCSR cases. The 177 bodies take a moment to build, so a case never builds its own.
[[nodiscard]] inline std::shared_ptr<const sim::PhysicsWorld> provingGroundsWorld()
{
    thread_local const std::shared_ptr<const sim::PhysicsWorld> world =
        std::make_shared<const sim::PhysicsWorld>(sim::provingGrounds(), sim::HandlingDef{});
    return world;
}

// The angle in degrees between the kart's up and the world's up, from libm's acos (S1's tiltDeg).
[[nodiscard]] inline float tiltDegLibm(const sim::KartState& k)
{
    const core::Vec3 up = core::rotate(k.orientation, core::Vec3{0.0f, 1.0f, 0.0f});
    const float cosine = std::clamp(up.y, -1.0f, 1.0f);
    return std::acos(cosine) * 57.29578f;
}

// The kart's speed over the ground, in m/s: its velocity without the vertical part.
[[nodiscard]] inline float planarSpeed(const sim::KartState& k)
{
    return std::sqrt(k.velocity.x * k.velocity.x + k.velocity.z * k.velocity.z);
}

// MXCSR as a thread starts with it, and as a GL driver can leave it: round up and no flush-to-zero (ADR-002 rule 4).
inline constexpr uint32_t kCleanMxcsr = 0x1F80, kHostileMxcsr = 0x5F80;

// The calling thread's MXCSR settings, without the sticky exception flags (the low six bits), which a test's own
// arithmetic may set.
[[nodiscard]] inline uint32_t mxcsrSettings()
{
    return _mm_getcsr() & ~uint32_t{0x3F};
}

// Runs f on a new thread whose MXCSR is `mxcsr`, and returns what it returns. A thread of its own, so that the setting
// never leaks into the test's, and so that a PhysicsWorld it builds there (provingGroundsWorld) is built under it.
template <typename F> [[nodiscard]] std::invoke_result_t<F> onThreadWithMxcsr(uint32_t mxcsr, F f)
{
    std::invoke_result_t<F> result{};
    std::thread thread([&] {
        _mm_setcsr(mxcsr);
        result = f();
    });
    thread.join();
    return result;
}

// A sweeper that answers from a function and counts how often it was asked: the arena replaced by a script. Phase 3
// and the pair separations take their answers from it.
class ScriptedSweeper final : public sim::ChassisSweeper {
  public:
    using Answer = std::function<sim::SweepResult(core::Vec3 from, core::Vec3 displacement)>;
    explicit ScriptedSweeper(Answer answer) : answer_(std::move(answer)) {}

    [[nodiscard]] sim::SweepResult sweep(core::Vec3 from, core::Quat, core::Vec3 displacement) const override
    {
        ++calls_;
        return answer_(from, displacement);
    }
    [[nodiscard]] int calls() const { return calls_; }

  private:
    Answer answer_;
    mutable int calls_ = 0;
};

// The answers a script gives: open space, where the kart ends up `displacement` from `from`; and a wall facing +z that
// stops the kart where it is.
[[nodiscard]] inline sim::SweepResult freeSweep(core::Vec3 from, core::Vec3 displacement)
{
    sim::SweepResult r;
    r.position = from + displacement;
    return r;
}

[[nodiscard]] inline sim::SweepResult wallSweep(core::Vec3 from)
{
    sim::SweepResult r;
    r.position = from;
    r.contacts[0].normal = {0.0f, 0.0f, 1.0f};
    r.contactCount = 1;
    return r;
}

// Every seat's input for one tick, and a run's worth of them.
using KartInputs = std::array<sim::InputCmd, sim::kMaxKarts>;
using InputTape = std::vector<KartInputs>;

// The mixed scenario (20 entities) set up in the simulation's state.
inline void setUpMixedScenario(sim::Simulation& simulation, sim::Site site)
{
    sim::MixedScenarioOptions options;
    options.site = site;
    options.entities = 20;
    sim::setupMixedScenario(simulation.state(), simulation.handling(), options);
}

// M3's combat run (Task 13): the mixed scenario's eight karts on `site`, with none of M1's test entities, each holding
// a full weapon so that all four are used: seats 0-1 a Stinger, 2-3 Tri-Rockets, 4-5 Pocket Mines, 6-7 a Spike Ring.
inline void setUpCombatScenario(sim::Simulation& simulation, sim::Site site)
{
    sim::MixedScenarioOptions options;
    options.site = site;
    options.entities = 0;
    sim::setupMixedScenario(simulation.state(), simulation.handling(), options);
    constexpr std::array<sim::WeaponKind, 4> kWeapons{sim::WeaponKind::Stinger, sim::WeaponKind::TriRockets,
                                                      sim::WeaponKind::PocketMines, sim::WeaponKind::SpikeRing};
    for (std::size_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        sim::KartState& kart = simulation.state().karts[seat];
        kart.weapon = static_cast<uint8_t>(kWeapons[seat / 2]);
        kart.ammo = sim::weaponDef(kWeapons[seat / 2]).ammo;
    }
}

using ScenarioSetUp = void (*)(sim::Simulation&, sim::Site);

// What a run of the mixed scenario left behind.
struct MixedScenarioRun {
    InputTape tape;               // the inputs the drivers gave, tick by tick
    std::vector<uint64_t> hashes; // hashWorld after each tick
    // Indexed by EventKind's value, the last kind included (M3: KartWrecked 6, LootPicked 7).
    std::array<int, static_cast<std::size_t>(sim::EventKind::LootPicked) + 1> eventsOfKind{};
    bool everySortedAndStamped = true; // every tick's events ascending, and stamped with the tick that made them
    uint32_t dropped = 0;
    float farthestFromCentre = 0.0f; // planar, over every tick and seat
};

// `ticks` ticks of the mixed scenario through advance, on the proving grounds with the default handling, every seat
// driven by S1's scripted driver (a fire tap every `firePressEveryTicks`, or none) from the live state, under `rules`
// (M1's test range by default).
[[nodiscard]] inline MixedScenarioRun driveMixedScenario(sim::Site site, int ticks, uint16_t firePressEveryTicks,
                                                         uint64_t matchSeed, const sim::MatchRules& rules = {},
                                                         ScenarioSetUp setUp = setUpMixedScenario)
{
    sim::Simulation simulation(provingGroundsWorld(), sim::HandlingDef{}, matchSeed, rules);
    setUp(simulation, site);
    std::vector<sim::ScriptedDriver> drivers;
    drivers.reserve(sim::kMaxKarts);
    for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
        drivers.push_back(sim::mixedDriverFor(seat, site, firePressEveryTicks));
    }
    const core::Vec3 centre = site == sim::Site::Open ? sim::proving::kOpenSiteCentre : sim::proving::kDeckSiteCentre;
    MixedScenarioRun run;
    sim::EventBuffer events;
    for (int t = 0; t < ticks; ++t) {
        KartInputs inputs{};
        for (uint8_t seat = 0; seat < sim::kMaxKarts; ++seat) {
            inputs[seat] = drivers[seat].think(simulation.state(), seat, simulation.state().tick);
        }
        const sim::Tick before = simulation.state().tick;
        events.clear();
        simulation.advance(inputs, events);
        run.tape.push_back(inputs);
        run.hashes.push_back(sim::hashWorld(simulation.state()));
        run.dropped += events.dropped;
        run.everySortedAndStamped = run.everySortedAndStamped && std::ranges::is_sorted(events.view());
        for (const sim::SimEvent& e : events.view()) {
            run.everySortedAndStamped = run.everySortedAndStamped && e.tick == before;
            ++run.eventsOfKind[static_cast<std::size_t>(e.kind)];
        }
        for (const sim::KartState& kart : simulation.state().karts) {
            run.farthestFromCentre =
                std::max(run.farthestFromCentre, std::hypot(kart.position.x - centre.x, kart.position.z - centre.z));
        }
    }
    return run;
}

// What replayMixedScenario saw.
struct MixedScenarioReplay {
    std::vector<uint64_t> hashes; // hashWorld after each tick
    bool startedCanonical = false;
    bool mxcsrKept = true;     // the thread's settings were the same after the constructor and after every call
    sim::QuantizedWorld q;     // quantizeNow at the end of the tape
    uint64_t restoredHash = 0; // a second Simulation's state after restore(q)
};

// A recorded tape through advance (or, with viaStep, through step and applyQuantization on the even ticks), then
// quantizeNow and a restore into a second Simulation, on the calling thread, whatever its MXCSR is.
[[nodiscard]] inline MixedScenarioReplay replayMixedScenario(const InputTape& tape, sim::Site site, uint64_t matchSeed,
                                                             bool viaStep = false, const sim::MatchRules& rules = {},
                                                             ScenarioSetUp setUp = setUpMixedScenario)
{
    const uint32_t entry = mxcsrSettings();
    MixedScenarioReplay result;
    sim::Simulation simulation(provingGroundsWorld(), sim::HandlingDef{}, matchSeed, rules);
    result.startedCanonical = sim::hashWorld(simulation.state()) == sim::hashWorld(sim::emptyWorld(matchSeed));
    result.mxcsrKept = mxcsrSettings() == entry;
    setUp(simulation, site);
    sim::EventBuffer events;
    for (const KartInputs& inputs : tape) {
        events.clear();
        if (viaStep) {
            if (simulation.state().tick % sim::kQuantizeEveryTicks == 0) {
                sim::applyQuantization(simulation.state());
            }
            simulation.step(inputs, events);
        } else {
            simulation.advance(inputs, events);
        }
        result.hashes.push_back(sim::hashWorld(simulation.state()));
        result.mxcsrKept = result.mxcsrKept && mxcsrSettings() == entry;
    }
    result.q = simulation.quantizeNow();
    sim::Simulation client(provingGroundsWorld(), sim::HandlingDef{}, matchSeed, rules);
    client.restore(result.q);
    result.restoredHash = sim::hashWorld(client.state());
    result.mxcsrKept = result.mxcsrKept && mxcsrSettings() == entry;
    return result;
}

} // namespace kr::test
