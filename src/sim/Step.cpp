// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/Step.hpp"

#include "core/FpEnv.hpp"
#include "core/Vec3.hpp"
#include "sim/match/MatchPhases.hpp"
#include "sim/world/ArenaFeatures.hpp"
#include "sim/world/PhysicsWorld.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#ifdef KR_SIM_PHASE_TIMERS
#include <chrono>
#include <span>
#endif

namespace kr::sim {

namespace {

// The parts of stepWorld that a profiling build times (the CMake option KR_SIM_PHASE_TIMERS, off by default; Task 23):
// phases 1-2, 3, 4, 5 and 6, the events' sort, and the whole call. SimBench.cpp's kPhaseNames names them in this
// order: the link checks only how many there are, so a reordering here must reorder that list too.
enum class Part : std::size_t { Drive, Sweep, Contacts, Entities, Timers, Sort, Whole, Count };

#ifdef KR_SIM_PHASE_TIMERS
constexpr std::size_t kPartCount = static_cast<std::size_t>(Part::Count);
// This thread's latest stepWorld, in nanoseconds. Constant-initialised, so no static initialiser runs for it, and one
// per thread, so that a server thread and a client stepping at once do not share it.
thread_local constinit std::array<int64_t, kPartCount> tLastStepNanos{};
#endif

// Reads the clock between the parts of one stepWorld in a profiling build, and is empty, and free, in any other. It
// writes nothing but this thread's timings, so it changes no result.
class PartClock {
  public:
#ifdef KR_SIM_PHASE_TIMERS
    PartClock() = default;
    PartClock(const PartClock&) = delete;
    PartClock& operator=(const PartClock&) = delete;
    ~PartClock() { tLastStepNanos[static_cast<std::size_t>(Part::Whole)] = nanos(Clock::now() - start_); }

    // The time since the previous lap, or since the start, is `part`'s.
    void lap(Part part)
    {
        const Clock::time_point now = Clock::now();
        tLastStepNanos[static_cast<std::size_t>(part)] = nanos(now - last_);
        last_ = now;
    }

  private:
    using Clock = std::chrono::steady_clock;
    static int64_t nanos(Clock::duration d) { return std::chrono::duration_cast<std::chrono::nanoseconds>(d).count(); }
    Clock::time_point start_ = Clock::now();
    Clock::time_point last_ = start_;
#else
    void lap(Part /*part*/) {}
#endif
};

// The four wheel bits of KartState::flags: a wheel in contact. kGrounded needs two of them.
constexpr uint8_t kWheelBits = kWheel0 | kWheel1 | kWheel2 | kWheel3;

// Whether a kart takes part in the tick: it is in the match and driving. A wrecked kart (M3) is as idle as an empty
// seat.
// The same test is written twice more, with the same body: isLive in kart/KartContacts.cpp and
// takesPartInEntityPhase in world/EntityCollision.hpp. M3's wreck change must change all three together.
[[nodiscard]] bool isLive(const KartState& k)
{
    return k.active != 0 && k.life == LifeState::Driving;
}

// What a seat that is not driven hands to the later phases: it stays where it is and touches nothing (S1).
[[nodiscard]] KartScratch idleScratch(const KartState& k)
{
    KartScratch scratch;
    scratch.startPosition = k.position;
    return scratch;
}

// A timer in ticks counts down to 0 and stays there: the field is unsigned, so a decrement from 0 would wrap to 65,535.
void countDown(uint16_t& timer)
{
    if (timer > 0) {
        --timer;
    }
}

// Phase 6's timers. airTicks reads the wheel bits that driveKart wrote this tick (S1 sim.cpp:514): a kart with one
// wheel down is not in the air even though it is not kGrounded. It saturates like wallTicks, so a kart that falls for
// 18 minutes does not wrap to 0 and look landed.
void tickTimers(WorldState& w)
{
    for (KartState& kart : w.karts) {
        if (!isLive(kart)) {
            continue;
        }
        countDown(kart.boostTicks);
        countDown(kart.landingTicks);
        countDown(kart.stunTicks);
        countDown(kart.freezeTicks);
        countDown(kart.invulnTicks);
        countDown(kart.weaponCooldown);
        if ((kart.flags & kWheelBits) != 0) {
            kart.airTicks = 0;
        } else if (kart.airTicks < UINT16_MAX) {
            ++kart.airTicks;
        }
    }
    for (auto& row : w.pairCooldown) {
        for (uint8_t& cooldown : row) {
            if (cooldown > 0) {
                --cooldown;
            }
        }
    }
}

// A kart that has fallen out of the world (fellOut: below the kill height, or in a hazard, M6 D4) goes back to its
// seat's spawn (m18). It is judged after every phase, so the position that is out of range never reaches a snapshot.
void replaceFallenKarts(const StepContext& ctx, WorldState& w)
{
    const std::array<SpawnPoint, kMaxKarts>& spawns = ctx.world.spawns();
    for (std::size_t seat = 0; seat < w.karts.size(); ++seat) {
        KartState& kart = w.karts[seat];
        if (isLive(kart) && fellOut(ctx.world.features(), kart)) {
            placeAtSpawn(kart, ctx.handling, spawns[seat]);
        }
    }
}

// M3's combat tick (Step.hpp), beside M1's step, which stays as it was (D1). The caller holds the simulation's MXCSR
// and has zeroed the counters.
void stepCombat(const StepContext& ctx, WorldState& w, std::span<const InputCmd, kMaxKarts> inputs, EventBuffer& events,
                StepDiagnostics& counters, PartClock& clock)
{
    const MatchRules& rules = *ctx.rules;
    const bool over = matchOver(w, rules);
    // After the end every input is neutral (D3): the karts coast to rest, and nobody fires.
    std::array<InputCmd, kMaxKarts> cmds{};
    if (!over) {
        std::copy(inputs.begin(), inputs.end(), cmds.begin());
    }

    // Phases 1 and 2, a spiked kart on the Spike Ring's handling and one in Overdrive on Overdrive's (handlingFor).
    std::array<KartScratch, kMaxKarts> scratch{};
    for (std::size_t seat = 0; seat < w.karts.size(); ++seat) {
        KartState& kart = w.karts[seat];
        if (!isLive(kart)) {
            scratch[seat] = idleScratch(kart);
        } else {
            driveKart(ctx.world, handlingFor(kart, ctx.handling), kart, cmds[seat], scratch[seat], counters);
        }
    }
    clock.lap(Part::Drive);
    // Phase 3.
    for (std::size_t seat = 0; seat < w.karts.size(); ++seat) {
        if (isLive(w.karts[seat])) {
            applyArenaSweep(ctx.sweeper, ctx.handling, w.karts[seat], scratch[seat], counters);
        }
    }
    clock.lap(Part::Sweep);
    // Phases 4 and 5 push into the tick's own buffer, which collectRams reads and which joins `events` last, so that
    // an overflow drops bumps and entity events, never a wreck or a pickup (review minor 3).
    EventBuffer local;
    uint32_t touchingPairs = 0;
    resolveKartContacts(ctx.handling, w, scratch, ctx.sweeper, local, counters, &touchingPairs);
    DamageList damage;
    if (!over) {
        collectRams(w, touchingPairs, local.view(), damage); // 4b
    }
    clock.lap(Part::Contacts);
    // Phase 5: this tick's presses fire first, so a rocket is stepped in the tick it is fired; then 5c applies every
    // hit of the tick at once (ADR-004's two phases): nothing reads health before it.
    fireWeapons(ctx, w, cmds, local, damage);
    stepEntities(ctx.world, ctx.handling, w, scratch, local, counters, over ? nullptr : &damage);
    if (!over) {
        applyDamage(rules, ctx, w, damage, events);
    }
    clock.lap(Part::Entities);
    // Phase 6: the timers, the arena's features (M6), then respawns and void deaths, then the loot boxes. The last two
    // run after the end too, for their clean-up (review minor 1).
    tickTimers(w);
    stepArenaFeatures(ctx, w);
    stepMatchFlow(ctx, w, events);
    stepLoot(ctx, w, events);
    clock.lap(Part::Timers);

    for (const SimEvent& e : local.view()) {
        events.push(e);
    }
    events.dropped += local.dropped;
    events.sortCanonical();
    ++w.tick;
    clock.lap(Part::Sort);
}

} // namespace

void placeAtSpawn(KartState& k, const HandlingDef& h, const SpawnPoint& s)
{
    const core::ScopedSimFpState fpState;
    const core::Vec3 position = s.ground + core::Vec3{0.0f, rideHeight(h), 0.0f};
    placeKart(k, h, position, s.yawRad, 0.0f);
}

#ifdef KR_SIM_PHASE_TIMERS
// Declared again, with no header, in SimBench.cpp, its one reader: only a profiling build has it.
void copyLastStepPhaseNanos(std::span<int64_t, kPartCount> out)
{
    std::copy(tLastStepNanos.begin(), tLastStepNanos.end(), out.begin());
}
#endif

void stepWorld(const StepContext& ctx, WorldState& w, std::span<const InputCmd, kMaxKarts> inputs, EventBuffer& events,
               StepDiagnostics* diag)
{
    PartClock clock; // first, so that the whole call is timed, its MXCSR guard included
    const core::ScopedSimFpState fpState;
    StepDiagnostics localDiag;
    StepDiagnostics& counters = diag != nullptr ? *diag : localDiag;
    // driveKart and the sweeps add to four of the counters and assign the fifth, so a reused diag would mix ticks.
    counters = StepDiagnostics{};
    if (ctx.rules != nullptr && ctx.rules->combat) {
        stepCombat(ctx, w, inputs, events, counters, clock);
        return;
    }

    // Phases 1 and 2. The scratch lives for this tick only; every live kart's startPosition is set here, before the
    // pair phase reads it (a zero start would make every pair with that kart a spurious fast pair).
    std::array<KartScratch, kMaxKarts> scratch{};
    for (std::size_t seat = 0; seat < w.karts.size(); ++seat) {
        KartState& kart = w.karts[seat];
        if (isLive(kart)) {
            driveKart(ctx.world, ctx.handling, kart, inputs[seat], scratch[seat], counters);
        } else {
            scratch[seat] = idleScratch(kart);
        }
    }
    clock.lap(Part::Drive);
    // Phase 3.
    for (std::size_t seat = 0; seat < w.karts.size(); ++seat) {
        if (isLive(w.karts[seat])) {
            applyArenaSweep(ctx.sweeper, ctx.handling, w.karts[seat], scratch[seat], counters);
        }
    }
    clock.lap(Part::Sweep);
    // Phase 4 pushes its bump events before phase 5's, so when the buffer overflows it is the entity events that are
    // dropped, and the same ones on every peer.
    resolveKartContacts(ctx.handling, w, scratch, ctx.sweeper, events, counters);
    clock.lap(Part::Contacts);
    // Phase 5: the presses of this tick fire first, so a rocket is stepped in the tick it is fired.
    fireTestLaunchers(w, inputs, events);
    stepEntities(ctx.world, ctx.handling, w, scratch, events, counters);
    clock.lap(Part::Entities);
    // Phase 6.
    tickTimers(w);
    stepArenaFeatures(ctx, w);
    replaceFallenKarts(ctx, w);
    clock.lap(Part::Timers);

    events.sortCanonical();
    ++w.tick;
    clock.lap(Part::Sort);
}

} // namespace kr::sim
