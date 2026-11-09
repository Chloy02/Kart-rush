// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// S1's several-kart criteria (Task 18, ADR-003): a side push off the ledge, a kart pinned against a wall, head-ons at
// speeds that tunnel without a swept test, and a pile-up of eight, all through the real step on the proving grounds.
// The permutation cases are ADR-003's "contact outcomes never depend on id order", checked bit for bit.
//
// Two kinds of number appear. S1's own (the push distances, the peak speeds after a head-on, the wall pin's 0.451 m,
// the pile-up's 0.067 s) were measured by the spike's independent run, and this port reproduces them. The oblique
// head-ons' velocities and positions after the first contact are this port's: the swept pair takes its normal from the
// last sub-step before the touch and its depth from the end-of-tick capsules, so the number of sub-steps, the speed
// above which a pair is swept and the depth rule all show in them, and that is why they are pinned. The last case pins,
// at their boundaries, three constants of phase 4 that no driven scenario reaches exactly.
#include "core/DetMath.hpp"
#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"
#include "core/Rng.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/Phases.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/tools/MultiKartScenarios.hpp"
#include "support/MathTestSupport.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <span>

using namespace kr::sim;
using kr::core::Vec3;
using kr::test::nearlyEqual;

namespace kr::test {
namespace {

const HandlingDef kHandling{};

[[nodiscard]] bool sameBytes(const KartState& a, const KartState& b)
{
    return std::memcmp(&a, &b, sizeof(KartState)) == 0;
}

// Whether two two-kart runs ended in the same bytes, kart for kart by role, with the same bump cooldown.
template <typename Run> [[nodiscard]] bool sameOutcome(const Run& a, const Run& b)
{
    return sameBytes(a.finalKarts[0], b.finalKarts[0]) && sameBytes(a.finalKarts[1], b.finalKarts[1]) &&
           a.pairCooldown == b.pairCooldown;
}

// Whether two pile-ups left every identity in the same bytes, and every pair of identities with the same cooldown, when
// the second one seated identity i at seatsB[i] and the first at seatsA[i].
[[nodiscard]] bool samePileUp(const PileUpRun& a, std::span<const uint8_t, kMaxKarts> seatsA, const PileUpRun& b,
                              std::span<const uint8_t, kMaxKarts> seatsB)
{
    bool same = true;
    for (std::size_t id = 0; id < kMaxKarts; ++id) {
        same = same && sameBytes(a.finalKarts[seatsA[id]], b.finalKarts[seatsB[id]]);
        for (std::size_t other = 0; other < kMaxKarts; ++other) {
            same = same && a.pairCooldown[seatsA[id]][seatsA[other]] == b.pairCooldown[seatsB[id]][seatsB[other]];
        }
    }
    return same;
}

[[nodiscard]] bool bothActive(const std::array<KartState, 2>& karts)
{
    return karts[0].active == 1 && karts[1].active == 1;
}

// An occupied slot whose position, velocity and orientation are all finite: identical NaN bytes would compare equal,
// and an empty slot would compare equal to another empty one.
[[nodiscard]] bool activeAndFinite(const KartState& k)
{
    return k.active == 1 && std::isfinite(k.position.x) && std::isfinite(k.position.y) && std::isfinite(k.position.z) &&
           std::isfinite(k.velocity.x) && std::isfinite(k.velocity.y) && std::isfinite(k.velocity.z) &&
           std::isfinite(k.orientation.x) && std::isfinite(k.orientation.y) && std::isfinite(k.orientation.z) &&
           std::isfinite(k.orientation.w);
}

// Eight karts that start overlapping in a lopsided ring and drive on. It is not an S1 scenario: orienting every pair by
// its seats' order instead of by position left the bytes of S1's pile-up unchanged (most likely the fixed-point sums
// absorb the last-bit differences that swapping a pair's order causes), so that pile-up cannot tell the two apart. A
// tight, uneven start has dozens of contacts with no symmetry, and there the same change alters the bytes. Identity i
// sits at angle i·45° + 0.12 rad·(i mod 3), stretched by `wobble` differently in x and z, faces the centre turned by
// `yawJitter`·(i mod 4), and moves at `startSpeed`; throttle stays on. No two are at one position. By seat, as
// PileUpRun is.
struct RingRun {
    std::array<KartState, kMaxKarts> finalKarts{};
    std::array<std::array<uint8_t, kMaxKarts>, kMaxKarts> pairCooldown{};
    int kartContacts = 0, bumps = 0;
    int fewestTicksBetweenBumps = 1 << 20; // over every pair that was bumped twice
    bool bumpSeatsAscending = true;        // every KartBump named the lower seat first (the wire's convention)
    std::array<std::array<int, kMaxKarts>, kMaxKarts> bumpsOfPair{}; // [lower seat][higher seat]

    [[nodiscard]] int bumpsBetween(std::size_t x, std::size_t y) const
    {
        return bumpsOfPair[std::min(x, y)][std::max(x, y)];
    }
};

[[nodiscard]] RingRun runTightRing(float radius, float wobble, float yawJitter, float startSpeed,
                                   std::span<const uint8_t, kMaxKarts> seatOfIdentity)
{
    const kr::core::ScopedSimFpState fpState;
    Simulation simulation(provingGroundsWorld(), kHandling);
    const float y = rideHeight(kHandling);
    for (std::size_t id = 0; id < kMaxKarts; ++id) {
        const float angle = static_cast<float>(id) * (kr::core::kTwoPi / static_cast<float>(kMaxKarts)) +
                            0.12f * static_cast<float>(id % 3);
        float s = 0.0f;
        float c = 0.0f;
        kr::core::det::sinCos(angle, s, c);
        const float stretchX = 1.0f + wobble * static_cast<float>((static_cast<int>(id) * 5) % 7 - 3) / 3.0f;
        const float stretchZ = 1.0f + wobble * static_cast<float>((static_cast<int>(id) * 3) % 5 - 2) / 2.0f;
        placeKart(simulation.state().karts[seatOfIdentity[id]], kHandling,
                  Vec3{proving::kOpenX + radius * stretchX * s, y, radius * stretchZ * c},
                  angle + kr::core::kPi + yawJitter * static_cast<float>(id % 4), startSpeed);
    }
    std::array<InputCmd, kMaxKarts> inputs{};
    for (InputCmd& input : inputs) {
        input.throttle = 127;
    }
    RingRun run;
    EventBuffer events;
    std::array<std::array<int, kMaxKarts>, kMaxKarts> lastBump{};
    for (auto& row : lastBump) {
        row.fill(-1);
    }
    for (int t = 0; t < 120; ++t) {
        StepDiagnostics diag;
        events.clear();
        simulation.advance(inputs, events, &diag);
        run.kartContacts += static_cast<int>(diag.kartContacts);
        run.bumps += static_cast<int>(diag.bumps);
        for (const SimEvent& e : events.view()) {
            if (e.kind == EventKind::KartBump) {
                run.bumpSeatsAscending = run.bumpSeatsAscending && e.seatA < e.seatB;
                ++run.bumpsOfPair[std::min(e.seatA, e.seatB)][std::max(e.seatA, e.seatB)];
                int& last = lastBump[std::min(e.seatA, e.seatB)][std::max(e.seatA, e.seatB)];
                if (last >= 0) {
                    run.fewestTicksBetweenBumps = std::min(run.fewestTicksBetweenBumps, t - last);
                }
                last = t;
            }
        }
    }
    run.finalKarts = simulation.state().karts;
    run.pairCooldown = simulation.state().pairCooldown;
    return run;
}

} // namespace
} // namespace kr::test

using kr::test::activeAndFinite;
using kr::test::bitsOf;
using kr::test::bothActive;
using kr::test::kHandling;
using kr::test::runTightRing;
using kr::test::sameBytes;
using kr::test::sameOutcome;
using kr::test::samePileUp;

TEST_SUITE("sim/scenarios-multi") {
TEST_CASE("a side push off the 1 m ledge at 10 and 20 m/s pushes the target off and never flips it")
{
    struct Case {
        float speed, pushDistance, targetPeakSpeed; // S1's figures
    };
    for (const Case c : {Case{10.0f, 8.16f, 11.8f}, Case{20.0f, 11.86f, 14.7f}}) {
        CAPTURE(c.speed);
        const LedgePushRun run = runLedgePush(kr::test::provingGroundsWorld(), kHandling, c.speed, false);
        REQUIRE(run.finite);
        CHECK(bothActive(run.finalKarts)); // an empty slot would pass the tilt check with its zero quaternion
        CHECK(run.contactTick >= 0);       // the pusher did reach the target
        CHECK(run.pushedOff);
        CHECK_FALSE(run.flipped);
        CHECK(run.targetMaxTiltDeg <= 90.0f);
        MESSAGE("push distance " << run.pushDistance << " m, target peak speed " << run.targetPeakSpeed
                                 << " m/s, worst tilt " << run.targetMaxTiltDeg << " deg");
        CHECK(nearlyEqual(run.pushDistance, c.pushDistance, 0.05f));
        CHECK(nearlyEqual(run.targetPeakSpeed, c.targetPeakSpeed, 0.1f));
    }
}

TEST_CASE("a kart pinned against the railing or the wall by a 20 m/s push stays out of the arena")
{
    for (const bool railing : {true, false}) {
        CAPTURE(railing);
        // S1's figures to its three digits: the parked kart's centre ends 0.451 m (railing) or 0.452 m (wall) from the
        // face and the pair's residual overlap is 0.002 m, which is the contact slop. They move with the blocked-kart
        // rule (the partner takes the whole separation), with the arena response of the Jacobi sweeps, and with the
        // slop; tolerance 0.3 mm.
        const float faceDistance = railing ? 0.4514f : 0.4518f;
        const WallPinRun run = runWallPin(kr::test::provingGroundsWorld(), kHandling, railing, false);
        REQUIRE(run.finite);
        CHECK(bothActive(run.finalKarts));
        CHECK(run.contactTick >= 0);
        CHECK(run.pinnedPenetration < 0.02f);
        CHECK(run.pusherPenetration < 0.02f);
        CHECK_FALSE(run.tunnelled);
        CHECK(run.maxRise < 0.3f);
        CHECK(run.maxTiltDeg < 30.0f);
        // Not vacuous: the parked kart was pressed up to the face (S1: 0.451 m for a 0.45 m radius) and the pusher
        // rests against its side, one chassis width away.
        CHECK(nearlyEqual(run.minFaceDistance, faceDistance, 0.0003f));
        CHECK(nearlyEqual(run.maxPairPenetration, kHandling.separationSlop, 0.0002f));
        const float apart = run.finalKarts[1].position.z - run.finalKarts[0].position.z;
        CHECK(nearlyEqual(apart, 2.0f * kHandling.chassisRadius + kHandling.chassisHalfLen, 0.02f));
    }
}

TEST_CASE("karts closing at 40, 50, 60 and 80 m/s do not tunnel through each other")
{
    struct Case {
        float speedEach, offset, peakSpeedAfter; // S1's, except for 30 m/s each, which S1 never ran: this port's
    };
    // 30 m/s each at 5 cm is the run on which S1's bare "past each other and closer than two radii" test cries tunnel,
    // wrongly: the karts bounce, creep sideways under throttle and slide round each other, resting the contact slop
    // inside each other. It pins HeadOnRun::tunnelled's margin: without it this case fails.
    for (const Case c : {Case{20.0f, 0.0f, 4.5f}, Case{20.0f, 0.6f, 18.5f}, Case{25.0f, 0.0f, 5.0f},
                         Case{40.0f, 0.0f, 6.1f}, Case{30.0f, 0.05f, 11.69f}}) {
        CAPTURE(c.speedEach);
        CAPTURE(c.offset);
        const HeadOnRun run = runHeadOn(kr::test::provingGroundsWorld(), kHandling, c.speedEach, c.offset);
        REQUIRE(run.finite);
        CHECK(bothActive(run.finalKarts));
        CHECK(run.contactTick >= 0);
        CHECK_FALSE(run.tunnelled);
        CHECK(run.maxPairPenetration <= 0.003f);
        CHECK(run.bumps >= 1);
        // Every one of these closes faster than a pair can be judged without a sweep, and meets once: one swept pair.
        CHECK(run.tunnelFixes == 1);
        CHECK(nearlyEqual(run.maxSpeedAfter, c.peakSpeedAfter, 0.15f));
    }
}

TEST_CASE("oblique head-ons at 40 and 80 m/s closing are swept to their first touch and deflect by it")
{
    // The first kart's velocity and position (x, z) after the tick of the first contact, the position from the open
    // area's centre line (x) and the pair's mean line (z). The swept pair's normal comes from the last sub-step before
    // the touch and its depth from the end-of-tick capsules along that normal, so these move with the sub-step count,
    // with the speed above which a pair is swept and with the depth rule.
    struct Case {
        float speedEach, offset, vx, vz, x, z;
    };
    const std::array cases = {Case{20.0f, 0.05f, -4.4311f, 1.3167f, -0.9979f, 0.0421f},
                              Case{20.0f, 0.3f, -2.3463f, 7.1299f, -0.9474f, 0.2331f},
                              Case{20.0f, 0.6f, 5.0821f, 12.4087f, -0.8046f, 0.3965f},
                              Case{40.0f, 0.05f, -5.9695f, 2.2539f, -0.9974f, 0.0509f},
                              Case{40.0f, 0.3f, -2.3196f, 12.1891f, -0.9322f, 0.2809f},
                              Case{40.0f, 0.6f, 10.0299f, 20.8484f, -0.7427f, 0.4768f}};
    float previousDeflection = 0.0f;
    for (const Case& c : cases) {
        CAPTURE(c.speedEach);
        CAPTURE(c.offset);
        const HeadOnRun run = runHeadOn(kr::test::provingGroundsWorld(), kHandling, c.speedEach, c.offset);
        REQUIRE(run.finite);
        REQUIRE(bothActive(run.contactKarts));
        CHECK_FALSE(run.tunnelled);
        CHECK(run.tunnelFixes >= 1);
        CHECK(run.bumps >= 1);
        const KartState& a = run.contactKarts[0]; // from -x, on the +z side
        const KartState& b = run.contactKarts[1];
        // Equal masses, equal and opposite approach: the exchange leaves no net momentum on either axis.
        CHECK(nearlyEqual(a.velocity.x + b.velocity.x, 0.0f, 0.02f));
        CHECK(nearlyEqual(a.velocity.z + b.velocity.z, 0.0f, 0.02f));
        // They glance off each other: each is thrown away from the other's side. The sign tells a flipped normal.
        CHECK(a.velocity.z > 0.0f);
        CHECK(b.velocity.z < 0.0f);
        CHECK(nearlyEqual(a.velocity.x, c.vx, 0.03f));
        CHECK(nearlyEqual(a.velocity.z, c.vz, 0.03f));
        CHECK(nearlyEqual(a.position.x - proving::kOpenX, c.x, 0.004f));
        CHECK(nearlyEqual(a.position.z - 100.0f, c.z, 0.004f));
        // More offset, more sideways: the normal leans further from the line of approach.
        if (c.offset > 0.05f) {
            CHECK(a.velocity.z > previousDeflection);
        }
        previousDeflection = a.velocity.z;
    }
}

TEST_CASE("an 8-kart pile-up resolves within half a second and no kart goes faster than 25 m/s afterwards")
{
    for (const bool hold : {false, true}) {
        CAPTURE(hold);
        const PileUpRun run = runPileUp(kr::test::provingGroundsWorld(), kHandling, hold, kIdentitySeats);
        REQUIRE(run.finite);
        CHECK(run.firstContact >= 0);
        CHECK(run.resolveSeconds <= 0.5f);
        CHECK(run.maxSpeedAfter <= 25.0f);
        CHECK(run.maxRise < 0.05f);
        CHECK(run.finalPairPenetration < 0.02f);
        for (const KartState& k : run.finalKarts) {
            CHECK(k.active == 1);
        }
        // S1's figures, 0.067 s and 20.7 / 20.8 m/s: a swept pair judged as a slow one, or a slow one as swept, moves
        // them.
        MESSAGE("resolve " << run.resolveSeconds << " s, peak speed " << run.maxSpeedAfter << " m/s");
        CHECK(run.resolveSeconds <= 0.07f);
        CHECK(nearlyEqual(run.maxSpeedAfter, hold ? 20.8f : 20.7f, 0.15f));
    }
}

TEST_CASE("the pile-up with its seats permuted gives the same states and cooldowns for every identity")
{
    // Identity i sits in seat permutation[i]; every row is a permutation of 0..7.
    const std::array<std::array<uint8_t, kMaxKarts>, 4> permutations = {{{5, 2, 7, 0, 3, 6, 1, 4},   // ADR-003's
                                                                         {7, 6, 5, 4, 3, 2, 1, 0},   // reversed
                                                                         {3, 4, 5, 6, 7, 0, 1, 2},   // rotated
                                                                         {1, 0, 3, 2, 5, 4, 7, 6}}}; // pairs swapped
    for (const bool hold : {true, false}) {
        CAPTURE(hold);
        const PileUpRun plain = runPileUp(kr::test::provingGroundsWorld(), kHandling, hold, kIdentitySeats);
        REQUIRE(plain.firstContact >= 0);
        for (const auto& permutation : permutations) {
            CAPTURE(permutation[0]);
            const PileUpRun permuted = runPileUp(kr::test::provingGroundsWorld(), kHandling, hold, permutation);
            REQUIRE(permuted.firstContact == plain.firstContact);
            CHECK(samePileUp(plain, kIdentitySeats, permuted, permutation));
            // Not vacuous: the seats did move, so seat for seat the two runs differ.
            int seatsThatDiffer = 0;
            for (std::size_t seat = 0; seat < kMaxKarts; ++seat) {
                seatsThatDiffer += sameBytes(plain.finalKarts[seat], permuted.finalKarts[seat]) ? 0 : 1;
            }
            CHECK(seatsThatDiffer >= 6);
        }
    }
}

TEST_CASE("a tight, uneven ring of karts gives the same states and cooldowns with its seats permuted")
{
    struct Layout {
        float radius, wobble, yawJitter, startSpeed;
    };
    const std::array<std::array<uint8_t, kMaxKarts>, 2> permutations = {
        {{5, 2, 7, 0, 3, 6, 1, 4}, {7, 6, 5, 4, 3, 2, 1, 0}}};
    for (const Layout l :
         {Layout{1.5f, 0.4f, 0.5f, 9.0f}, Layout{1.2f, 0.2f, 0.5f, 3.0f}, Layout{1.5f, 0.5f, 0.3f, 6.0f}}) {
        CAPTURE(l.radius);
        CAPTURE(l.wobble);
        const kr::test::RingRun plain = runTightRing(l.radius, l.wobble, l.yawJitter, l.startSpeed, kIdentitySeats);
        REQUIRE(plain.kartContacts >= 30); // a crowd, not a graze
        for (const KartState& k : plain.finalKarts) {
            CHECK(activeAndFinite(k));
        }
        MESSAGE(plain.kartContacts << " contacts, " << plain.bumps << " bumps");
        CHECK(plain.bumps >= 3);
        CHECK(plain.bumpSeatsAscending);
        // The scripted bump is rate-limited per pair: a pair that is bumped again waits out its cooldown.
        CHECK(plain.fewestTicksBetweenBumps >= kHandling.bumpCooldownTicks);
        for (const auto& permutation : permutations) {
            CAPTURE(permutation[0]);
            const kr::test::RingRun permuted = runTightRing(l.radius, l.wobble, l.yawJitter, l.startSpeed, permutation);
            CHECK(permuted.kartContacts == plain.kartContacts);
            CHECK(permuted.bumps == plain.bumps);
            CHECK(permuted.bumpSeatsAscending);
            for (const KartState& k : permuted.finalKarts) {
                CHECK(activeAndFinite(k));
            }
            bool same = true;
            for (std::size_t id = 0; id < kMaxKarts; ++id) {
                same = same && sameBytes(plain.finalKarts[id], permuted.finalKarts[permutation[id]]);
                for (std::size_t other = 0; other < kMaxKarts; ++other) {
                    same = same &&
                           plain.pairCooldown[id][other] == permuted.pairCooldown[permutation[id]][permutation[other]];
                    // The bump events name the same pair of identities, whichever seats they sit in.
                    same = same &&
                           plain.bumpsBetween(id, other) == permuted.bumpsBetween(permutation[id], permutation[other]);
                }
            }
            CHECK(same);
        }
    }
}

TEST_CASE("the ledge push and both wall pins give the same result with the two seats swapped")
{
    for (const float speed : {10.0f, 20.0f}) {
        CAPTURE(speed);
        const LedgePushRun push = runLedgePush(kr::test::provingGroundsWorld(), kHandling, speed, false);
        const LedgePushRun swapped = runLedgePush(kr::test::provingGroundsWorld(), kHandling, speed, true);
        CHECK(push.targetSeat != swapped.targetSeat);
        CHECK(push.contactTick >= 0);
        CHECK(sameOutcome(push, swapped));
    }
    for (const bool railing : {false, true}) {
        CAPTURE(railing);
        const WallPinRun pin = runWallPin(kr::test::provingGroundsWorld(), kHandling, railing, false);
        const WallPinRun swapped = runWallPin(kr::test::provingGroundsWorld(), kHandling, railing, true);
        CHECK(pin.pinnedSeat != swapped.pinnedSeat);
        CHECK(pin.contactTick >= 0);
        CHECK(sameOutcome(pin, swapped));
    }
}

TEST_CASE("head-ons give the same result with the two seats swapped, swept pairs included")
{
    struct Case {
        float speedEach, offset;
    };
    // Straight and oblique, below and above the speed that needs a sweep. The two karts are never at the same position.
    for (const Case c : {Case{20.0f, 0.0f}, Case{20.0f, 0.3f}, Case{20.0f, 0.6f}, Case{25.0f, 0.0f}, Case{40.0f, 0.05f},
                         Case{40.0f, 0.3f}, Case{40.0f, 0.6f}}) {
        CAPTURE(c.speedEach);
        CAPTURE(c.offset);
        const HeadOnRun run = runHeadOn(kr::test::provingGroundsWorld(), kHandling, c.speedEach, c.offset, false);
        const HeadOnRun swapped = runHeadOn(kr::test::provingGroundsWorld(), kHandling, c.speedEach, c.offset, true);
        CHECK(run.seatFromMinusX != swapped.seatFromMinusX);
        CHECK(run.tunnelFixes >= 1);
        CHECK(sameOutcome(run, swapped));
        CHECK(sameBytes(run.contactKarts[0], swapped.contactKarts[0]));
        CHECK(sameBytes(run.contactKarts[1], swapped.contactKarts[1]));
        CHECK(run.contactTick == swapped.contactTick);
        CHECK(run.tunnelFixes == swapped.tunnelFixes);
    }
}

TEST_CASE("phase 4's thresholds hold at their boundaries, which no driven scenario reaches exactly")
{
    const kr::core::ScopedSimFpState fpState;
    const float y = rideHeight(kHandling);
    kr::test::ScriptedSweeper freeSpace(kr::test::freeSweep);

    // One resolveKartContacts call on seats 0 and 1, with the karts' start-of-tick positions as given. Returns what
    // the call left in w and the step diagnostics.
    struct Outcome {
        WorldState world;
        StepDiagnostics diag;
    };
    const auto resolve = [&](WorldState w, Vec3 startA, Vec3 startB) {
        std::array<KartScratch, kMaxKarts> scratch{};
        scratch[0].startPosition = startA;
        scratch[1].startPosition = startB;
        EventBuffer events;
        Outcome out;
        resolveKartContacts(kHandling, w, scratch, freeSpace, events, out.diag);
        out.world = w;
        return out;
    };

    SUBCASE("a pair that moves exactly 0.8 chassis radii relative to each other in a tick is swept, one that moves "
            "less is not")
    {
        // Seat 0 ends its tick 0.74 m from the parked seat 1 (inside the 0.9 m of contact), having started 1.1 m from
        // it. The threshold is 0.8 · chassisRadius, in float as the phase computes it; a move of exactly that is swept
        // (>=), and the float below it is judged at the end of the tick as it stands.
        const float threshold = 0.8f * kHandling.chassisRadius;
        for (const float move : {threshold, std::nextafter(threshold, 0.0f)}) {
            CAPTURE(move);
            WorldState w = emptyWorld(1);
            placeKart(w.karts[0], kHandling, Vec3{move, y, 0.0f}, kr::core::kHalfPi, 0.0f);
            placeKart(w.karts[1], kHandling, Vec3{2.2f, y, 0.0f}, kr::core::kHalfPi, 0.0f);
            const Outcome out = resolve(w, Vec3{0.0f, y, 0.0f}, w.karts[1].position);
            CHECK(out.diag.kartContacts == 1);
            CHECK(out.diag.tunnelFixes == (move == threshold ? 1u : 0u));
        }
    }

    SUBCASE("a closing speed of exactly bumpMinClosing is no bump, and a hair above it is one")
    {
        // End to end along z, overlapping, at rest in the scratch (no motion this tick): the response sees only the
        // velocities, whose difference along the normal (0, 0, 1) is exactly 1.5 m/s the first time.
        const float above = 0.7500002f; // a few floats above 0.75, so that its sum with 0.75 is above 1.5
        for (const float slower : {0.75f, above}) {
            CAPTURE(slower);
            WorldState w = emptyWorld(1);
            placeKart(w.karts[0], kHandling, Vec3{0.0f, y, 0.0f}, 0.0f, 0.0f);
            placeKart(w.karts[1], kHandling, Vec3{0.0f, y, 1.0f}, 0.0f, 0.0f);
            w.karts[0].velocity = {0.0f, 0.0f, 0.75f};
            w.karts[1].velocity = {0.0f, 0.0f, -slower};
            const Outcome out = resolve(w, w.karts[0].position, w.karts[1].position);
            const bool bump = slower == above;
            CHECK(out.diag.bumps == (bump ? 1u : 0u));
            CHECK(out.world.pairCooldown[0][1] == (bump ? kHandling.bumpCooldownTicks : 0));
            CHECK((out.world.karts[0].flags & kBumped) == (bump ? kBumped : 0));
        }
    }

    SUBCASE("axes that cross 5 micrometres apart have no direction of their own, and 20 micrometres apart have")
    {
        // Seat 0 along x, seat 1 along z, crossing over each other. Their closest points are one above the other: a
        // vertical normal when the gap can be trusted, and the horizontal fallback (+x, the centres coinciding) when it
        // cannot. The pair is at rest, so only the separation shows: 0.449 m up and down, or 0.449 m along x.
        for (const float gap : {5.0e-6f, 2.0e-5f}) {
            CAPTURE(gap);
            WorldState w = emptyWorld(1);
            placeKart(w.karts[0], kHandling, Vec3{0.0f, y, 0.0f}, kr::core::kHalfPi, 0.0f);
            placeKart(w.karts[1], kHandling, Vec3{0.0f, y + gap, 0.0f}, 0.0f, 0.0f);
            const Outcome out = resolve(w, w.karts[0].position, w.karts[1].position);
            const Vec3 moved = out.world.karts[1].position - w.karts[1].position;
            if (gap < 1.0e-5f) {
                CHECK(moved.x > 0.3f);
                CHECK(std::fabs(moved.y) < 0.01f);
            } else {
                CHECK(moved.y > 0.4f);
                CHECK(std::fabs(moved.x) < 1.0e-3f);
            }
            CHECK_FALSE(kr::test::hasNaN(out.world.karts[0].position));
            CHECK_FALSE(kr::test::hasNaN(out.world.karts[1].position));
        }
    }
}
TEST_CASE("order independence at an exact tie in x, or in x and z: the seat never decides, bit for bit")
{
    const kr::core::ScopedSimFpState fpState;
    const float y = rideHeight(kHandling);
    kr::test::ScriptedSweeper freeSpace(kr::test::freeSweep);
    // A pair is ordered by position, x then z then y, and by seat only when all three are equal. Karts in a row, or one
    // parked in line with another, tie in x exactly (advance puts positions on a 1 mm lattice), and then z and y
    // decide. An orientation that fell back on the seat after x, or after x and z, would give the two seatings
    // different last bits (the closest points of two capsules are the same only up to which comes first), and those
    // bits then differ in the karts. Two overlapping karts in seats 0 and 1, then in 1 and 0, each at a random pose.
    // The scenes of the first pass tie in x and differ in z and y; those of the second tie in x and z and differ in y
    // alone.
    constexpr int kScenes = 600;
    const std::array<float, 3> turns{0.0f, kr::core::kPi, kr::core::kHalfPi}; // parallel, antiparallel, crossing axes
    struct Resolved {
        WorldState world;
        StepDiagnostics diag;
    };
    for (const bool tieInZToo : {false, true}) {
        CAPTURE(tieInZToo);
        kr::core::Rng rng(0x7469'6573ULL, tieInZToo ? 2 : 1);
        int inContact = 0;
        int differing = 0;
        for (int i = 0; i < kScenes; ++i) {
            const float yaw = rng.nextFloat01() * kr::core::kTwoPi;
            const float turn = turns[static_cast<std::size_t>(i) % turns.size()];
            const Vec3 a{(rng.nextFloat01() - 0.5f) * 40.0f, y, (rng.nextFloat01() - 0.5f) * 40.0f};
            // Overlapping: the centres are at most 0.63 m apart and the radii sum to 0.9 m.
            const Vec3 offset{0.0f, 0.01f + 0.2f * rng.nextFloat01(),
                              tieInZToo ? 0.0f : (rng.nextFloat01() - 0.5f) * 1.2f};
            const Vec3 b = a + offset;
            const Vec3 va{(rng.nextFloat01() - 0.5f) * 8.0f, 0.0f, (rng.nextFloat01() - 0.5f) * 8.0f};
            const Vec3 vb{(rng.nextFloat01() - 0.5f) * 8.0f, 0.0f, (rng.nextFloat01() - 0.5f) * 8.0f};
            REQUIRE(a.x == b.x);
            REQUIRE((a.z == b.z) == tieInZToo);

            const auto resolve = [&](std::size_t seatOfA, std::size_t seatOfB) {
                Resolved r;
                r.world = emptyWorld(1);
                placeKart(r.world.karts[seatOfA], kHandling, a, yaw, 0.0f);
                placeKart(r.world.karts[seatOfB], kHandling, b, yaw + turn, 0.0f);
                r.world.karts[seatOfA].velocity = va;
                r.world.karts[seatOfB].velocity = vb;
                std::array<KartScratch, kMaxKarts> scratch{};
                scratch[seatOfA].startPosition = a;
                scratch[seatOfB].startPosition = b;
                EventBuffer events;
                resolveKartContacts(kHandling, r.world, scratch, freeSpace, events, r.diag);
                return r;
            };
            const Resolved aFirst = resolve(0, 1);
            const Resolved bFirst = resolve(1, 0);
            inContact += static_cast<int>(aFirst.diag.kartContacts);
            const bool same =
                sameBytes(aFirst.world.karts[0], bFirst.world.karts[1]) &&
                sameBytes(aFirst.world.karts[1], bFirst.world.karts[0]) &&
                aFirst.world.pairCooldown[0][1] == bFirst.world.pairCooldown[0][1] &&
                bitsOf(aFirst.diag.maxPairPenetrationAfter) == bitsOf(bFirst.diag.maxPairPenetrationAfter);
            differing += same ? 0 : 1;
        }
        CHECK(inContact == kScenes); // every scene is a contact
        CHECK(differing == 0);
    }
}
} // TEST_SUITE("sim/scenarios-multi")
