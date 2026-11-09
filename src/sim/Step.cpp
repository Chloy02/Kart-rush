// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/Step.hpp"

#include "core/FpEnv.hpp"
#include "core/Vec3.hpp"
#include "sim/world/EntityCollision.hpp"
#include "sim/world/PhysicsWorld.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace kr::sim {

namespace {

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

// A kart that has fallen out of the world goes back to its seat's spawn (m18). It is judged after every phase, so the
// position that is out of range never reaches a snapshot.
void replaceFallenKarts(const StepContext& ctx, WorldState& w)
{
    const std::array<SpawnPoint, kMaxKarts>& spawns = ctx.world.spawns();
    for (std::size_t seat = 0; seat < w.karts.size(); ++seat) {
        KartState& kart = w.karts[seat];
        if (isLive(kart) && kart.position.y < kEntityKillHeight) {
            placeAtSpawn(kart, ctx.handling, spawns[seat]);
        }
    }
}

} // namespace

void placeAtSpawn(KartState& k, const HandlingDef& h, const SpawnPoint& s)
{
    const core::ScopedSimFpState fpState;
    const core::Vec3 position = s.ground + core::Vec3{0.0f, rideHeight(h), 0.0f};
    placeKart(k, h, position, s.yawRad, 0.0f);
}

void stepWorld(const StepContext& ctx, WorldState& w, std::span<const InputCmd, kMaxKarts> inputs, EventBuffer& events,
               StepDiagnostics* diag)
{
    const core::ScopedSimFpState fpState;
    StepDiagnostics localDiag;
    StepDiagnostics& counters = diag != nullptr ? *diag : localDiag;
    // driveKart and the sweeps add to four of the counters and assign the fifth, so a reused diag would mix ticks.
    counters = StepDiagnostics{};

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
    // Phase 3.
    for (std::size_t seat = 0; seat < w.karts.size(); ++seat) {
        if (isLive(w.karts[seat])) {
            applyArenaSweep(ctx.sweeper, ctx.handling, w.karts[seat], scratch[seat], counters);
        }
    }
    // Phase 4 pushes its bump events before phase 5's, so when the buffer overflows it is the entity events that are
    // dropped, and the same ones on every peer.
    resolveKartContacts(ctx.handling, w, scratch, ctx.sweeper, events, counters);
    // Phase 5: the presses of this tick fire first, so a rocket is stepped in the tick it is fired.
    fireTestLaunchers(w, inputs, events);
    stepEntities(ctx.world, ctx.handling, w, scratch, events, counters);
    // Phase 6.
    tickTimers(w);
    replaceFallenKarts(ctx, w);

    events.sortCanonical();
    ++w.tick;
}

} // namespace kr::sim
