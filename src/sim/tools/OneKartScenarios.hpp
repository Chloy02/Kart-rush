// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Spike S1's one-kart scenarios as runners (spikes/s1/src/tests.cpp, ADR-003's S1 criteria): a ramp, a seam, the
// bridge, a drop, a wall run and the inside corner. Each drives one kart on the proving grounds through
// Simulation::advance, as the server and the client do, from S1's positions, speeds, inputs and tick counts, and
// returns the figures its criteria name. The tests hold the figures to the criteria
// (tests/sim/OneKartScenarioTest.cpp), and --handling-test reports them (Task 24), so a figure here is what ADR-003
// measures, not a test's own opinion.
//
// Every runner takes the physics world the scenario runs in and the handling the kart drives with. The world must be
// the proving grounds, built on the calling thread; its chassis and wheel radii are baked into it, so `h` must carry
// the chassisRadius, chassisHalfLen and wheelRadius that the world was built with (Simulation's rule). Every other
// field of `h` is read live, which is how runDrop's callers switch the landing assist off. A runner opens its own
// floating-point guard (ADR-002 rule 4), so its figures do not depend on the caller's MXCSR, and it uses core::det::
// maths only, as the rest of kr_sim does.
//
// "Moved" in the figures is measured from the kart's own spawn along its heading, `(sin yaw, cos yaw)` in the
// ground plane, and `active` says that the seat still held a driving kart at the end. Together they stop a run that
// never placed or never drove its kart from passing: an empty slot sits at the origin, which a bare distance check can
// take for progress.
#pragma once

#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"

#include <memory>

namespace kr::sim {

class PhysicsWorld;

// The angle in degrees between the kart's up and the world's up (S1's tiltDeg), from det::acos. 0 upright, 90 on its
// side, 180 on its roof.
[[nodiscard]] float tiltDeg(const KartState& k);

// A kart at `speed` towards +x on a ramp (kRampZ[rampIndex], 0, 1, 2 for 15, 25 and 35 degrees) with full throttle,
// from 30 m before the ramp's foot, until 1.5 s after it has landed beyond the lip, or 420 ticks. A speed above
// h.topSpeed starts with a 10 s boost, as S1's do (S1 compared with 20, which is the default top speed).
struct RampRun {
    float vEntry = 0;         // speed just before the ramp's foot (the last tick more than 1 m short of it)
    float vMinRamp = 1e9f;    // the slowest tick from 1 m before the foot to the lip
    float vLip = 0;           // speed on the first tick past the lip
    float airTime = 0;        // s, from the lip to the first tick, more than 3 after it, with a wheel on the ground
    float jumpDist = 0;       // m, along x from the lip to where that wheel touched
    float maxTiltAir = 0;     // degrees, the worst tilt between the lip and the landing
    float finalTilt = 180.0f; // degrees, 1.5 s after the landing (180 until there is a landing)
    float maxPen = 0;         // m, the deepest chassis penetration of the whole run
    float vAfterLand = 0;     // speed 1 s after the landing
    float worstTickDrop = 0;  // the largest fraction of speed lost in one tick, on the ramp
    float movedAlong = 0;     // m, along the spawn heading, when the run ended
    bool reachedLip = false;  // the kart's x passed the lip
    bool landed = false;      // a wheel touched the ground after the jump
    bool finite = true;       // the kart's position, velocity and orientation stayed finite
    bool active = false;      // the seat held a driving kart at the end
};
[[nodiscard]] RampRun runRamp(const std::shared_ptr<const PhysicsWorld>& world, const HandlingDef& h, int rampIndex,
                              float speed);

// A kart at 20 m/s towards +x along z = laneZ. Three runs, as S1's: full throttle from x = -40 to x = 78; coasting
// from x = -2 until x = 35; and coasting from x = 8 dropped from 1.5 m onto the strip, until x = 50. The criteria
// compare each lane's three figures with those of the control lane (proving::kControlZ), so a seam's loss is
// (control - lane) / control.
struct SeamRun {
    float minV = 1e9f;       // m/s, the slowest tick of the full-throttle run, from x = 2
    float coastV = 0;        // m/s, the speed on reaching x = 35 (0 if it never did)
    float landV = 0;         // m/s, the speed on reaching x = 50 after the drop (0 if it never did)
    float maxPen = 0;        // m, the deepest chassis penetration of the first and third runs
    float worstTickDrop = 0; // the largest fraction of speed lost in one tick of the full-throttle run
    float movedAlong = 1e9f; // m, along the spawn heading: the least of the three runs' progress
    bool active = false;     // the seat held a driving kart at the end of every run
};
[[nodiscard]] SeamRun runSeamLane(const std::shared_ptr<const PhysicsWorld>& world, const HandlingDef& h, float laneZ);

// A kart at 25 m/s along the bridge towards +x, three times (a speed above h.topSpeed starts with a boost, as the
// ramp's does): (a) on the deck with S1's slalom, a steer of 0.8 sin(0.7 x 2 pi t / 60 ticks), which leans on the rail
// on its side of the deck for a while (S1 calls it rubbing both), until the deck's end or 300 ticks; (b) on the road
// under the bridge, until 5 m past it or 240 ticks; (c) dropped 4 m onto the deck, until the deck's end or 240 ticks.
struct BridgeRun {
    float minDeckClear = 1e9f; // m, (a): the lowest the chassis sat relative to its ride height on the deck
    float maxDeckRise = -1e9f; // m, (a): the highest
    float maxTilt = 0;         // degrees, (a)
    float maxUnderY = 0;       // m, (b): the highest the chassis rose above its ride height
    float maxPen = 0;          // m, over all three runs
    float dropMinClear = 1e9f; // m, (c): the lowest the chassis sat relative to the deck's ride height
    float movedAlong = 1e9f;   // m, along the spawn heading: the least of the three runs' progress
    bool insideRails = true;   // (a): z stayed between the rails
    int railContactTicks = 0;  // (a): ticks with a wall contact: the slalom leaning on a rail (125 as S1 drives it)
    bool finite = true;        // (a)
    bool active = false;       // the seat held a driving kart at the end of every run
};
[[nodiscard]] BridgeRun runBridge(const std::shared_ptr<const PhysicsWorld>& world, const HandlingDef& h);

// A kart dropped from `heightM` above its ride height on the open floor at rest, for 240 ticks (4 s). Settled means
// within 2 cm of the final height and under 0.1 m/s.
struct DropRun {
    float bounce = 0;        // m, how far above the final height the chassis rose after the first upward speed
    float settle = 99.0f;    // s, from the first wheel contact until it stayed settled (99 if it never touched)
    float maxPen = 0;        // m, the deepest chassis penetration
    int touchdown = -1;      // the tick of the first wheel contact (-1 if none)
    bool chassisHit = false; // the chassis bottomed out on the floor
    bool active = false;     // the seat held a driving kart at the end
};
[[nodiscard]] DropRun runDrop(const std::shared_ptr<const PhysicsWorld>& world, const HandlingDef& h, float heightM);

// A kart at `speed` (boosted above top speed) at 6 m from a wall face at z = faceZ, heading angleDeg off the wall's
// line, on full throttle for 180 ticks. Tangential speed is the velocity along the wall (x).
struct WallRun {
    float maxPen = 0;        // m, the deepest chassis penetration
    float vtIn = 0;          // m/s, the tangential speed on the tick before the first wall contact
    float vtOut = 0;         // m/s, the tangential speed 30 ticks after it
    float minVt = 1e9f;      // m/s, the lowest tangential speed in those 30 ticks
    float worstTickDrop = 0; // the largest fraction of tangential speed lost in one of those ticks
    float maxRise = 0;       // m, the highest the chassis rose above its ride height
    float maxTilt = 0;       // degrees
    float movedAlong = 0;    // m, along the spawn heading, when the run ended
    bool tunnelled = false;  // the kart's z went past the wall's face
    bool touched = false;    // the chassis touched the wall
    bool active = false;     // the seat held a driving kart at the end
};
[[nodiscard]] WallRun runWallRun(const std::shared_ptr<const PhysicsWorld>& world, const HandlingDef& h, float faceZ,
                                 float speed, float angleDeg);

// The concave corner of the long wall and its end wall: a kart at 20 m/s heading 30 degrees off the long wall, on full
// throttle for 120 ticks (into the corner), then full reverse for 120.
struct CornerRun {
    float maxPen = 0;     // m, the deepest chassis penetration
    float maxRise = 0;    // m, the highest the chassis rose above its ride height
    float backedOut = 0;  // m, from where it stopped driving in to where it ended, 2 s later
    float gapX = 0;       // m, where it stopped driving in: the distance to the end wall (x)
    float gapZ = 0;       // m, and to the long wall (z)
    float movedAlong = 0; // m, along the spawn heading, where it stopped driving in
    bool through = false; // the kart's centre passed either wall's face
    bool active = false;  // the seat held a driving kart at the end
};
[[nodiscard]] CornerRun runInsideCorner(const std::shared_ptr<const PhysicsWorld>& world, const HandlingDef& h);

// ---------------------------------------------------------------------------------------------------------------------
// The criteria. ADR-003's S1 one-kart criteria as predicates on the figures above, so that the tests and
// --handling-test (Task 24) hold the runs to one set of thresholds. Each requires that the run placed and drove its
// kart: `active`, and progress from the kart's own spawn along its heading of at least the floor below (the 1b
// contract), because an empty slot sits at the origin and a threshold alone can pass with no state at all. A figure
// that a run leaves at its default (minV, coastV, landV, settle, finalTilt) fails here, so a run that never got where
// it measures cannot pass.
//
//   ramp    36 m: from 30 m before the ramp's foot to its 6 m lip;
//   seam    37 m: the shortest run (coasting from x = -2 to x = 35);
//   bridge  75 m: the 4 m drop's run (x = 24 to x = 99);
//   wall    30 m: 12 m to the wall at 30 degrees, then the slide;
//   corner  10 m: into the corner.
//
// The thresholds are strict where S1's are: "< 0.02 m" fails at exactly 0.02.

// Reached the lip and landed; tilt under 10 degrees 1.5 s later; penetration under 0.02 m; over 10 m/s one second after
// the landing; no tick of the ramp took 25% of the speed.
[[nodiscard]] bool passes(const RampRun& r);

// What a lane loses against the control lane as a fraction, three ways: the full-throttle minimum, the coast speed and
// the speed after the landing: (control - lane) / control, so a lane faster than the control has a negative loss.
struct SeamLoss {
    float throttle, coast, landing;
};
[[nodiscard]] SeamLoss seamLoss(const SeamRun& control, const SeamRun& lane);
// Both runs placed, driven and measured (the loss would compare two defaults otherwise); every loss under 5%; the
// lane's penetration under 0.02 m. `control` is the run at proving::kControlZ.
[[nodiscard]] bool seamPasses(const SeamRun& control, const SeamRun& lane);

// Clearance above -0.25 m on the deck and after the 4 m drop; inside both rails; rise under 0.3 m on the deck and on
// the road below; tilt under 30 degrees; penetration under 0.02 m.
[[nodiscard]] bool passes(const BridgeRun& b);

// The 3 m drop with the landing assist on: it touched down, settled within 0.5 s, bounced under 0.2 m, penetration
// under 0.02 m.
[[nodiscard]] bool passes(const DropRun& withAssist);
// The same drop with the assist off bounces at least 0.3 m, and more than with it: the assist is what does it.
[[nodiscard]] bool assistMatters(const DropRun& withAssist, const DropRun& withoutAssist);

// Touched the wall and slid (minimum tangential speed over 0.6 x its entry speed); penetration under 0.02 m; no
// tunnelling; rise under 0.3 m; tilt under 30 degrees.
[[nodiscard]] bool passes(const WallRun& w);
// What a wall of segments or a mesh takes in extra tangential speed against the single box, as a fraction of the box's
// minimum: (box - other) / box. snagPasses: under 5%, with both runs placed, driven and touching the wall.
[[nodiscard]] float snagLoss(const WallRun& box, const WallRun& other);
[[nodiscard]] bool snagPasses(const WallRun& box, const WallRun& other);

// Penetration under 0.02 m, never through either wall, backed out over 3 m in 2 s, rise under 0.3 m.
[[nodiscard]] bool passes(const CornerRun& c);

} // namespace kr::sim
