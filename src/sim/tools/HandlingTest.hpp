// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// kartrush --handling-test: ADR-003's measurement tool. It measures how the kart handles (spike S1's handling()
// method, driven through Simulation::advance as the server runs it), runs the one-kart and several-kart scenarios of
// Tasks 17 and 18 and records whether each of their criteria holds, and prints it all as JSON. The JSON without its
// timing line is pinned (tests/fixtures/handling-test.json), so that handling cannot drift by accident.
#pragma once

#include "sim/kart/HandlingDef.hpp"
#include "sim/tools/MultiKartScenarios.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kr::sim {

class PhysicsWorld;

// A figure that could not be measured (a run that never landed, a settle that never came) is NaN, never a default
// that looks like a result: toJson prints it as null, and the tool exits 1.
struct HandlingReport {
    float zeroTo95PctS = 0, brakeDistance20M = 0, reverseTopSpeed = 0, turnRadius10M = 0, turnRadius20M = 0, slip10 = 0,
          slip20 = 0;
    float driftStartSpeed = 0;                    // lowest speed whose full-steer slip >= 0.15 (plan decision)
    std::array<float, 3> rampJumpM{}, rampAirS{}; // 15, 25, 35 degrees at 20 m/s; the 25 degree ramp is the reference
    std::array<float, 2> ledgePushM{};            // at 10 and 20 m/s
    float drop3mSettleS = 0, drop3mBounceM = 0, pileUpResolveS = 0, pileUpPeakSpeed = 0;
    std::vector<std::pair<std::string, bool>> scenarios; // every criterion from Tasks 17 and 18, pass or fail
    float usPerTickMean = 0;                             // timing; never pinned
};

// Measures on `world`, which must be the proving grounds, built on the calling thread with chassis and wheel
// dimensions equal to those of `h` (the runners' rule). The runs go back to back on that one world. It holds the
// simulation's floating-point state for its duration, whatever the caller's MXCSR was.
//
// The handling figures are measured at full steer holding a speed with on/off throttle, from ticks 120 to 239 (S1's
// method). The drift-start speed is the lowest speed in 5, 6 ... 25 m/s whose slip is at least 0.15, the grip curve's
// first knee. The scenario list is in a fixed order and holds Task 17's own pass predicates and, for Task 18's
// runners, S1's criteria. The timing is the mean wall-clock time of one advance on S1's mixed scenario (the deck, 8
// karts, 20 entities); Task 23's --bench-sim is the proper benchmark.
[[nodiscard]] HandlingReport runHandlingMeasurements(std::shared_ptr<const PhysicsWorld> world, const HandlingDef& h);

// ADR-003's S1 several-kart criteria as predicates on Task 18's runs, whose runners carry none (their criteria lived in
// its tests), so that the handling report and the tests hold the runs to one set of thresholds, as Task 17's `passes`
// do for its own. Each requires that the run placed and drove its karts: finite, both karts active, and in contact (an
// empty slot sits at the origin, which a threshold alone can pass with no state at all). The thresholds are strict
// where S1's are: "< 0.02 m" fails at exactly 0.02.
//
// Ledge push: the target was pushed off the ledge and did not flip.
[[nodiscard]] bool passes(const LedgePushRun& r);
// Wall pin: penetration under 0.02 m for both karts, no tunnelling, rise under 0.3 m, tilt under 30 degrees.
[[nodiscard]] bool passes(const WallPinRun& r);
// Head-on: no tunnelling, and the contact is real. HeadOnRun::tunnelled has a 5 cm margin and cannot see a pass-through
// that the separation resolves sideways, so the criterion also needs the pair to have been bumped, the swept pair test
// to have engaged (closing speeds this high are only judged by a sweep), and an overlap left of under 0.02 m.
[[nodiscard]] bool passes(const HeadOnRun& r);
// Pile-up: resolved within 0.5 s (a pile-up that never does is 99 s), no kart faster than 1.25 x h.topSpeed afterwards,
// all eight karts there, and an overlap left of under 0.02 m.
[[nodiscard]] bool passes(const PileUpRun& r, const HandlingDef& h);

// ADR-003's "contact outcomes never depend on id order", as S1's phase-major checks judge it: the same scene run with
// two seat assignments ends in the same bytes for every kart (by role, for two karts; by identity, for the pile-up) and
// the same bump cooldowns. False for runs with an empty or non-finite kart, and for runs that did not seat anything
// differently, because then the check proves nothing. For the pile-up, seatsA and seatsB are the runs' seatOfIdentity,
// and each must be a permutation of 0..7.
[[nodiscard]] bool sameWhenSeatsSwapped(const LedgePushRun& a, const LedgePushRun& b);
[[nodiscard]] bool sameWhenSeatsSwapped(const WallPinRun& a, const WallPinRun& b);
[[nodiscard]] bool sameWhenSeatsPermuted(const PileUpRun& a, std::span<const uint8_t, kMaxKarts> seatsA,
                                         const PileUpRun& b, std::span<const uint8_t, kMaxKarts> seatsB);

// The report as JSON, one line per figure with two decimals (three for slip), identical text on Linux and MinGW
// (std::to_chars, never printf's %f). includeTiming adds the final "us_per_tick" line; without it the text is what is
// pinned.
[[nodiscard]] std::string toJson(const HandlingReport& r, bool includeTiming);

// The tool behind --handling-test, with the handling it measures. `args` are the arguments after the flag: none, or
// --no-timing. It builds the proving grounds for `h` on this thread, measures, and puts the JSON in `out`. Returns 0 if
// every figure was measured and every scenario passed, 1 if not (the JSON is still in `out`), and 2 for an argument it
// does not know (`out` is empty). If `measured` is given it receives the report that the JSON was made from, so that a
// test can read the figures of the very run that the tool printed.
[[nodiscard]] int runHandlingTool(std::span<const std::string_view> args, const HandlingDef& h, std::string& out,
                                  HandlingReport* measured = nullptr);

} // namespace kr::sim
