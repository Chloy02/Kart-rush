// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// S1's several-kart criteria as runners (S1 tests.cpp: runLedgePush, runWallPin, runHeadOn, runPileUp), on the proving
// grounds and through Simulation::advance, which is how the server and the client run a tick. Each returns the metrics
// its criteria name, and the final states and bump cooldowns that the seat-permutation checks compare (ADR-003:
// "contact outcomes never depend on id order"). The criteria themselves live in tests/sim/MultiKartScenarioTest.cpp
// and, for the handling report, in Task 24.
//
// Every runner builds its own Simulation on the world it is given, which must be used on the calling thread only, and
// opens its own ScopedSimFpState for its measurements (they query the physics world). The maths is det:: only; the
// figures are in metres, m/s and degrees. Every tick's step diagnostics are zeroed before the tick, so a figure that
// says "per tick" is that tick's and not a running total.
//
// A seat is where a kart sits and an identity is which kart it is: the poses of a scene belong to identities, so that
// moving an identity to another seat changes nothing about the scene.
#pragma once

#include "sim/SimTypes.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <span>

namespace kr::sim {

class PhysicsWorld;

// How many ticks each scenario runs (S1's).
inline constexpr int kLedgePushTicks = 240, kWallPinTicks = 120, kHeadOnTicks = 120, kPileUpTicks = 180;

// A kart that can be pushed over the ledge, and the one that pushes it. In a two-kart run the roles are fixed and the
// seats are the variable: finalKarts[0] is the target and finalKarts[1] the pusher, whichever seats they sat in.
struct LedgePushRun {
    float pushDistance = 0;     // the target's planar distance from where it was parked (m)
    float targetPeakSpeed = 0;  // the target's highest speed over the run (m/s)
    float targetMaxTiltDeg = 0; // the target's worst tilt over the run
    bool pushedOff = false;     // the target ended below the ledge's top, past its edge
    bool flipped = false;       // the target's tilt exceeded 90 degrees at some tick
    bool finite = true;         // every position, velocity and orientation stayed finite
    int contactTick = -1;       // the first tick on which the target was bumped; -1 if it never was
    uint8_t targetSeat = 0, pusherSeat = 0;
    std::array<KartState, 2> finalKarts{};
    uint8_t pairCooldown = 0; // the pair's bump cooldown at the end
};

// A kart parked against a wall (or the bridge's railing) and another driving into its side at 20 m/s and holding full
// throttle: finalKarts[0] is the parked kart and finalKarts[1] the pusher.
struct WallPinRun {
    float pinnedPenetration = 0, pusherPenetration = 0; // the deepest each chassis sank into the arena (m)
    float minFaceDistance = 0;    // the parked kart's closest approach to the face, centre to face (m)
    float maxPairPenetration = 0; // the worst kart-against-kart overlap after any tick (m)
    float maxRise = 0;            // the highest either kart rose above the surface it started on (m)
    float maxTiltDeg = 0;         // the worst tilt of either kart
    bool tunnelled = false;       // either kart's centre went past the wall's face
    bool finite = true;
    int contactTick = -1; // the first tick on which the parked kart was bumped; -1 if it never was
    uint8_t pinnedSeat = 0, pusherSeat = 0;
    std::array<KartState, 2> finalKarts{};
    uint8_t pairCooldown = 0;
};

// Two karts driving at each other on the open floor, side by side by a lateral offset: finalKarts[0] came from -x and
// finalKarts[1] from +x.
struct HeadOnRun {
    // They passed through each other: the one from -x got beyond the other while their lines were more than 5 cm
    // closer than the karts are wide. Karts that bounce and then creep round each other under throttle rest the
    // contact slop (2 mm) inside each other when they pass, which is not through, and S1's bare test counted it. The
    // flag cannot see a pass-through that the separation then resolves sideways (the same geometry), so read it with
    // tunnelFixes, bumps and the states at the contact.
    bool tunnelled = false;
    bool finite = true;
    float maxPairPenetration = 0; // the worst overlap after any tick (m)
    float maxSpeedAfter = 0;      // the highest speed of either kart from the first contact on (m/s)
    int contactTick = -1;         // the first tick with a kart contact; -1 if there was none
    int tunnelFixes = 0;          // the swept pairs used (StepDiagnostics::tunnelFixes, summed over the ticks)
    int bumps = 0;                // the scripted bumps (summed over the run)
    uint8_t seatFromMinusX = 0, seatFromPlusX = 1;
    std::array<KartState, 2> finalKarts{};
    std::array<KartState, 2> contactKarts{}; // the two karts as the tick of the first contact left them
    uint8_t pairCooldown = 0;
};

// Eight karts on a 12 m circle driving at its centre at 20 m/s.
struct PileUpRun {
    int firstContact = -1;     // the first tick with a kart contact; -1 if there was none
    float resolveSeconds = 99; // from the first contact until every pair stays under 2 cm for good; 99 if never
    float maxSpeedAfter = 0;   // the highest speed of any kart from the first contact on (m/s)
    float maxPlanarSpeedAfter = 0;
    float maxRise = 0;              // the highest any kart rose above its starting height (m)
    float finalPairPenetration = 0; // the worst overlap after the last tick (m)
    bool finite = true;
    // By seat, not by identity: seatOfIdentity[i] is where identity i sat.
    std::array<KartState, kMaxKarts> finalKarts{};
    std::array<std::array<uint8_t, kMaxKarts>, kMaxKarts> pairCooldown{};
};

// Parks a target 1.5 m from the 1 m ledge's edge, side on, and drives a pusher into its side at `speed` (m/s), full
// throttle until the bump and full brake after. swapSeats puts the target in seat 1 and the pusher in seat 0 (default:
// the other way round).
[[nodiscard]] LedgePushRun runLedgePush(std::shared_ptr<const PhysicsWorld> world, const HandlingDef& handling,
                                        float speed, bool swapSeats);

// Parks a kart against the 0.2 m railing on the bridge deck (railing) or against the long wall, side on, and drives
// another into its side at 20 m/s, full throttle all the way. swapSeats as for the ledge.
[[nodiscard]] WallPinRun runWallPin(std::shared_ptr<const PhysicsWorld> world, const HandlingDef& handling,
                                    bool railing, bool swapSeats);

// Two karts 30 m apart on the open floor, facing each other, both at full throttle at `speedEach` (boosted above top
// speed, as S1 does). Their lines are `lateralOffset` apart (z, split half and half). swapSeats puts the one from -x in
// seat 1 and the one from +x in seat 0 (default: seats 0 and 1).
[[nodiscard]] HeadOnRun runHeadOn(std::shared_ptr<const PhysicsWorld> world, const HandlingDef& handling,
                                  float speedEach, float lateralOffset, bool swapSeats = false);

// Eight karts, identity i at angle i·45° + 0.12 rad·(i mod 3) on a 12 m circle and facing its centre at 20 m/s, with
// throttle on until the first contact and then, if holdThrottle, still on, otherwise released. Identity i sits in seat
// seatOfIdentity[i], which must be a permutation of 0..7. Every identity's pose is the same whichever seat it sits in,
// so any difference between two runs is the seats' doing.
[[nodiscard]] PileUpRun runPileUp(std::shared_ptr<const PhysicsWorld> world, const HandlingDef& handling,
                                  bool holdThrottle, std::span<const uint8_t, kMaxKarts> seatOfIdentity);

// The identity permutation: identity i in seat i.
inline constexpr std::array<uint8_t, kMaxKarts> kIdentitySeats = {0, 1, 2, 3, 4, 5, 6, 7};

} // namespace kr::sim
