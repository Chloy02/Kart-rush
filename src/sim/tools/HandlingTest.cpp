// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/tools/HandlingTest.hpp"

#include "core/FpEnv.hpp"
#include "core/Log.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/tools/HeadlessTools.hpp"
#include "sim/tools/MixedScenario.hpp"
#include "sim/tools/MultiKartScenarios.hpp"
#include "sim/tools/OneKartScenarios.hpp"
#include "sim/tools/ScriptedDriver.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <optional>
#include <system_error>

namespace kr::sim {

namespace {

using core::Vec3;
using namespace proving;

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr uint16_t kBoostTicks = 600; // a run above top speed starts with a 10 s boost, as the scenario runners' do

// ADR-003's S1 criteria for the several-kart scenarios. Task 17's runners have their predicates in
// OneKartScenarios.hpp; Task 18's do not (their criteria live in its tests), so S1's are written down here. Penetration
// is the deepest chassis overlap of a run.
constexpr float kMaxPenetration = 0.02f;
constexpr float kMaxRise = 0.3f;
constexpr float kMaxTiltDeg = 30.0f;
constexpr float kPileUpResolveSeconds = 0.5f;
constexpr float kPileUpSpeedOverTop = 1.25f; // "no kart faster than 1.25x top speed afterwards"
constexpr float kDriftSlip = 0.15f;          // the grip curve's first knee: where the drift starts
constexpr int kTimingTicks = 600;

// A figure, or NaN if the run that gives it never got where it measures.
[[nodiscard]] float measured(bool got, float value)
{
    return got ? value : kNaN;
}

[[nodiscard]] float speedOf(const KartState& k)
{
    return core::length(k.velocity);
}

// One kart in seat 0 of a simulation of its own, driven through Simulation::advance as the server runs it (S1's
// Harness: setInput, then tick). The caller holds the floating-point guard.
class FloorKart {
  public:
    FloorKart(const std::shared_ptr<const PhysicsWorld>& world, const HandlingDef& h, Vec3 position, float speed,
              uint16_t boostTicks = 0)
        : simulation_(world, h)
    {
        placeKart(simulation_.state().karts[0], h, position, 0.0f, speed, boostTicks); // heading +z
    }

    // Throttle and steer as fractions of full, truncated toward zero into the input byte (S1's setInput).
    void drive(float throttle, float steer)
    {
        inputs_[0].throttle = static_cast<int8_t>(throttle * 127.0f);
        inputs_[0].steer = static_cast<int8_t>(steer * 127.0f);
    }

    void tick()
    {
        events_.clear();
        simulation_.advance(inputs_, events_);
    }

    [[nodiscard]] const KartState& kart() const { return simulation_.state().karts[0]; }

  private:
    Simulation simulation_;
    EventBuffer events_;
    std::array<InputCmd, kMaxKarts> inputs_{};
};

// ---- S1's handling() ------------------------------------------------------------------------------------------------

// From a standstill at full throttle to 95% of top speed, in seconds (NaN if not within 6 s).
[[nodiscard]] float zeroTo95(const std::shared_ptr<const PhysicsWorld>& world, const HandlingDef& h)
{
    FloorKart kart(world, h, {kOpenX, rideHeight(h), 0.0f}, 0.0f);
    kart.drive(1.0f, 0.0f);
    for (int t = 0; t < 360; ++t) {
        kart.tick();
        if (speedOf(kart.kart()) >= 0.95f * h.topSpeed) {
            return static_cast<float>(t + 1) / static_cast<float>(kTickHz);
        }
    }
    return kNaN;
}

// Full brake from top speed along +z until it is slower than 0.25 m/s: how far it went (NaN if not within 5 s).
[[nodiscard]] float brakeDistance(const std::shared_ptr<const PhysicsWorld>& world, const HandlingDef& h)
{
    FloorKart kart(world, h, {kOpenX, rideHeight(h), -60.0f}, h.topSpeed);
    kart.drive(-1.0f, 0.0f);
    const float z0 = kart.kart().position.z;
    for (int t = 0; t < 300; ++t) {
        kart.tick();
        if (kart.kart().velocity.z < 0.25f) {
            return kart.kart().position.z - z0;
        }
    }
    return kNaN;
}

// Full reverse from a standstill for 5 s: the highest speed.
[[nodiscard]] float reverseTop(const std::shared_ptr<const PhysicsWorld>& world, const HandlingDef& h)
{
    FloorKart kart(world, h, {kOpenX, rideHeight(h), 60.0f}, 0.0f);
    kart.drive(-1.0f, 0.0f);
    float top = 0.0f;
    for (int t = 0; t < 300; ++t) {
        kart.tick();
        top = std::max(top, speedOf(kart.kart()));
    }
    return top;
}

struct FullSteer {
    float radius = kNaN, slip = kNaN;
};

// Full lock at `speed`, held with on/off throttle (a speed above top speed starts with a boost): the turn radius
// (planar speed over yaw rate) and the slip ratio side / (side + forward), averaged over ticks 120 to 239.
[[nodiscard]] FullSteer fullSteerAt(const std::shared_ptr<const PhysicsWorld>& world, const HandlingDef& h, float speed)
{
    FloorKart kart(world, h, {kOpenX, rideHeight(h), 0.0f}, speed, speed > h.topSpeed ? kBoostTicks : 0);
    double sumRadius = 0.0, sumSlip = 0.0;
    int samples = 0;
    for (int t = 0; t < 240; ++t) {
        kart.drive(speedOf(kart.kart()) < speed ? 1.0f : 0.0f, 1.0f);
        kart.tick();
        if (t < 120) {
            continue;
        }
        const KartState& k = kart.kart();
        const float yawRate = std::fabs(k.angularVelocity.y);
        if (yawRate <= 1e-3f) {
            continue;
        }
        const Vec3 forward = core::rotate(k.orientation, {0.0f, 0.0f, 1.0f});
        const Vec3 right = core::rotate(k.orientation, {1.0f, 0.0f, 0.0f});
        const float vf = std::fabs(core::dot(k.velocity, forward));
        const float vs = std::fabs(core::dot(k.velocity, right));
        sumRadius += static_cast<double>(core::length({k.velocity.x, 0.0f, k.velocity.z}) / yawRate);
        sumSlip += static_cast<double>(vs / (vs + vf + 1e-3f));
        ++samples;
    }
    FullSteer result;
    if (samples > 0) {
        result.radius = static_cast<float>(sumRadius / samples);
        result.slip = static_cast<float>(sumSlip / samples);
    }
    return result;
}

// The turn radius and slip at 10 and 20 m/s, and the drift-start speed: the lowest of 5, 6 ... 25 m/s with slip of at
// least kDriftSlip (NaN if none). A speed's run is the same run whichever figure it serves, so each is made once, and
// the search stops at the first speed past the knee.
void measureHandling(const std::shared_ptr<const PhysicsWorld>& world, const HandlingDef& h, HandlingReport& r)
{
    r.zeroTo95PctS = zeroTo95(world, h);
    r.brakeDistance20M = brakeDistance(world, h);
    r.reverseTopSpeed = reverseTop(world, h);

    std::array<std::optional<FullSteer>, 21> runs; // 5 to 25 m/s
    const auto steerAt = [&](int speed) -> const FullSteer& {
        std::optional<FullSteer>& run = runs[static_cast<std::size_t>(speed - 5)];
        if (!run) {
            run = fullSteerAt(world, h, static_cast<float>(speed));
        }
        return *run;
    };
    r.driftStartSpeed = kNaN;
    for (int speed = 5; speed <= 25; ++speed) {
        if (steerAt(speed).slip >= kDriftSlip) {
            r.driftStartSpeed = static_cast<float>(speed);
            break;
        }
    }
    r.turnRadius10M = steerAt(10).radius;
    r.slip10 = steerAt(10).slip;
    r.turnRadius20M = steerAt(20).radius;
    r.slip20 = steerAt(20).slip;
}

// ---- Task 18's criteria ---------------------------------------------------------------------------------------------

[[nodiscard]] bool sameBytes(const KartState& a, const KartState& b)
{
    return std::memcmp(&a, &b, sizeof(KartState)) == 0;
}

// An occupied slot whose position, velocity and orientation are all finite: equal NaN bytes would compare equal, and so
// would two empty slots.
[[nodiscard]] bool activeAndFinite(const KartState& k)
{
    return k.active == 1 && std::isfinite(k.position.x) && std::isfinite(k.position.y) && std::isfinite(k.position.z) &&
           std::isfinite(k.velocity.x) && std::isfinite(k.velocity.y) && std::isfinite(k.velocity.z) &&
           std::isfinite(k.orientation.x) && std::isfinite(k.orientation.y) && std::isfinite(k.orientation.z) &&
           std::isfinite(k.orientation.w);
}

[[nodiscard]] bool bothAlive(const std::array<KartState, 2>& karts)
{
    return activeAndFinite(karts[0]) && activeAndFinite(karts[1]);
}

// Whether two two-kart runs ended in the same bytes, role for role, with the same bump cooldown, and seated role 0
// differently.
[[nodiscard]] bool sameWhenSeatsSwappedImpl(const std::array<KartState, 2>& a, uint8_t cooldownA, uint8_t seatA,
                                            const std::array<KartState, 2>& b, uint8_t cooldownB, uint8_t seatB)
{
    return bothAlive(a) && bothAlive(b) && seatA != seatB && sameBytes(a[0], b[0]) && sameBytes(a[1], b[1]) &&
           cooldownA == cooldownB;
}

[[nodiscard]] bool isPermutationOfSeats(std::span<const uint8_t, kMaxKarts> seats)
{
    std::array<bool, kMaxKarts> used{};
    for (const uint8_t seat : seats) {
        if (seat >= kMaxKarts || used[seat]) {
            return false;
        }
        used[seat] = true;
    }
    return true;
}

// ---- the scenarios --------------------------------------------------------------------------------------------------

struct Runner {
    const std::shared_ptr<const PhysicsWorld>& world;
    const HandlingDef& h;
    HandlingReport& report;

    void add(const char* name, bool ok) const { report.scenarios.emplace_back(name, ok); }
};

// Task 17: a ramp at each angle, three seams against the control lane, the bridge, the 3 m drop with and without the
// landing assist, three kinds of wall, and the corner. The ramp and drop figures go in the report.
void runOneKartScenarios(const Runner& run)
{
    constexpr std::array<const char*, 3> kRampNames = {"ramp 15 deg at 20 m/s", "ramp 25 deg at 20 m/s",
                                                       "ramp 35 deg at 20 m/s"};
    for (std::size_t i = 0; i < kRampNames.size(); ++i) {
        const RampRun ramp = runRamp(run.world, run.h, static_cast<int>(i), 20.0f);
        run.report.rampJumpM[i] = measured(ramp.landed, ramp.jumpDist);
        run.report.rampAirS[i] = measured(ramp.landed, ramp.airTime);
        run.add(kRampNames[i], passes(ramp));
    }

    // A seam's loss is measured against the control lane (the coarse floor), not against a constant.
    struct Lane {
        const char* name;
        float z;
    };
    const SeamRun control = runSeamLane(run.world, run.h, kControlZ);
    for (const Lane& lane : {Lane{"seam 0.25 m triangles at 20 m/s", 0.5f * (kSeamZ0 + kSeamZ1)},
                             Lane{"seam sliver triangles at 20 m/s", 0.5f * (kSliverZ0 + kSliverZ1)},
                             Lane{"seam box tiles at 20 m/s", 0.5f * (kTileZ0 + kTileZ1)}}) {
        run.add(lane.name, seamPasses(control, runSeamLane(run.world, run.h, lane.z)));
    }

    run.add("bridge at 25 m/s", passes(runBridge(run.world, run.h)));

    const DropRun with = runDrop(run.world, run.h, 3.0f);
    HandlingDef withoutAssist = run.h;
    withoutAssist.landingAssistTicks = 0;
    const DropRun without = runDrop(run.world, withoutAssist, 3.0f);
    run.report.drop3mSettleS = measured(with.touchdown >= 0, with.settle);
    run.report.drop3mBounceM = measured(with.touchdown >= 0, with.bounce);
    run.add("drop 3 m settles and bounces little", passes(with));
    run.add("drop 3 m: the landing assist matters", assistMatters(with, without));

    // The wall snag is measured against the single box's run (its minimum tangential speed).
    const WallRun box = runWallRun(run.world, run.h, kWallFaceZ, 25.0f, 30.0f);
    const WallRun segments = runWallRun(run.world, run.h, kSegWallFaceZ, 25.0f, 30.0f);
    const WallRun mesh = runWallRun(run.world, run.h, kMeshWallFaceZ, 25.0f, 30.0f);
    run.add("wall run 30 deg at 25 m/s: single box", passes(box));
    run.add("wall run 30 deg at 25 m/s: 2 m segments", passes(segments));
    run.add("wall run 30 deg at 25 m/s: triangle mesh", passes(mesh));
    run.add("wall snag: 2 m segments against the box", snagPasses(box, segments));
    run.add("wall snag: triangle mesh against the box", snagPasses(box, mesh));

    run.add("inside corner", passes(runInsideCorner(run.world, run.h)));
}

// Task 18: the ledge push at 10 and 20 m/s, both wall pins, the four head-ons, the pile-up with the throttle released
// and held, and S1's four seat-order checks. The push distances and the held pile-up's figures go in the report.
void runMultiKartScenarios(const Runner& run)
{
    const auto& world = run.world;
    const HandlingDef& h = run.h;

    const LedgePushRun push10 = runLedgePush(world, h, 10.0f, false);
    const LedgePushRun push20 = runLedgePush(world, h, 20.0f, false);
    run.report.ledgePushM[0] = measured(push10.contactTick >= 0, push10.pushDistance);
    run.report.ledgePushM[1] = measured(push20.contactTick >= 0, push20.pushDistance);
    run.add("ledge push at 10 m/s", passes(push10));
    run.add("ledge push at 20 m/s", passes(push20));

    const WallPinRun pinRailing = runWallPin(world, h, true, false);
    const WallPinRun pinWall = runWallPin(world, h, false, false);
    run.add("wall pin at 20 m/s: railing", passes(pinRailing));
    run.add("wall pin at 20 m/s: wall", passes(pinWall));

    struct HeadOn {
        const char* name;
        float speedEach, offset;
    };
    for (const HeadOn& headOn :
         {HeadOn{"head-on, 40 m/s closing", 20.0f, 0.0f}, HeadOn{"head-on, 40 m/s closing, 0.6 m offset", 20.0f, 0.6f},
          HeadOn{"head-on, 50 m/s closing", 25.0f, 0.0f}, HeadOn{"head-on, 80 m/s closing", 40.0f, 0.0f}}) {
        run.add(headOn.name, passes(runHeadOn(world, h, headOn.speedEach, headOn.offset)));
    }

    const PileUpRun released = runPileUp(world, h, false, kIdentitySeats);
    const PileUpRun held = runPileUp(world, h, true, kIdentitySeats);
    run.report.pileUpResolveS = measured(held.firstContact >= 0 && held.resolveSeconds < 99.0f, held.resolveSeconds);
    run.report.pileUpPeakSpeed = measured(held.firstContact >= 0, held.maxSpeedAfter);
    run.add("pile-up of 8, throttle released", passes(released, h));
    run.add("pile-up of 8, throttle held", passes(held, h));

    // S1's phase-major checks: the 20 m/s push and both pins with the two seats swapped, and the pile-up with
    // ADR-003's permutation of the seats.
    const LedgePushRun push20Swapped = runLedgePush(world, h, 20.0f, true);
    const WallPinRun pinRailingSwapped = runWallPin(world, h, true, true);
    const WallPinRun pinWallSwapped = runWallPin(world, h, false, true);
    run.add("seat order: ledge push at 20 m/s", sameWhenSeatsSwapped(push20, push20Swapped));
    run.add("seat order: wall pin, railing", sameWhenSeatsSwapped(pinRailing, pinRailingSwapped));
    run.add("seat order: wall pin, wall", sameWhenSeatsSwapped(pinWall, pinWallSwapped));
    constexpr std::array<uint8_t, kMaxKarts> kPermutedSeats = {5, 2, 7, 0, 3, 6, 1, 4};
    const PileUpRun permuted = runPileUp(world, h, true, kPermutedSeats);
    run.add("seat order: pile-up of 8", sameWhenSeatsPermuted(held, kIdentitySeats, permuted, kPermutedSeats));
}

// ---- the timing -----------------------------------------------------------------------------------------------------

// The mean wall-clock time of one advance, in microseconds, on S1's mixed scenario on the deck: 8 karts driven by the
// scripted drivers, 20 entities, fire off.
[[nodiscard]] float meanMicrosecondsPerTick(const std::shared_ptr<const PhysicsWorld>& world, const HandlingDef& h)
{
    Simulation simulation(world, h);
    MixedScenarioOptions options;
    options.site = Site::Deck;
    options.entities = 20;
    setupMixedScenario(simulation.state(), h, options);
    std::vector<ScriptedDriver> drivers;
    drivers.reserve(kMaxKarts);
    for (uint8_t seat = 0; seat < kMaxKarts; ++seat) {
        drivers.push_back(mixedDriverFor(seat, Site::Deck));
    }
    EventBuffer events;
    std::array<InputCmd, kMaxKarts> inputs{};
    double totalMicroseconds = 0.0;
    for (int t = 0; t < kTimingTicks; ++t) {
        for (uint8_t seat = 0; seat < kMaxKarts; ++seat) {
            inputs[seat] = drivers[seat].think(simulation.state(), seat, simulation.state().tick);
        }
        events.clear();
        const auto start = std::chrono::steady_clock::now();
        simulation.advance(inputs, events);
        totalMicroseconds +=
            std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
    }
    return static_cast<float>(totalMicroseconds / kTimingTicks);
}

// ---- the JSON -------------------------------------------------------------------------------------------------------

// A figure in fixed notation with `decimals` decimals, from std::to_chars (libstdc++'s own on Linux and MinGW alike, so
// the text is the same on both), or null if it is not a finite number. A tiny negative figure prints as zero rather
// than as -0.00.
void appendNumber(std::string& out, float value, int decimals)
{
    if (!std::isfinite(value)) {
        out += "null";
        return;
    }
    std::array<char, 64> text{};
    const auto [end, error] =
        std::to_chars(text.data(), text.data() + text.size(), value, std::chars_format::fixed, decimals);
    if (error != std::errc{}) {
        out += "null";
        return;
    }
    std::string_view digits(text.data(), static_cast<std::size_t>(end - text.data()));
    if (digits.front() == '-' && digits.find_first_not_of("-0.") == std::string_view::npos) {
        digits.remove_prefix(1);
    }
    out += digits;
}

void appendString(std::string& out, std::string_view value)
{
    constexpr std::string_view kHex = "0123456789abcdef";
    out += '"';
    for (const char c : value) {
        const auto byte = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (byte < 0x20) {
            out += "\\u00";
            out += kHex[byte >> 4];
            out += kHex[byte & 0xF];
        } else {
            out += c;
        }
    }
    out += '"';
}

void appendField(std::string& out, std::string_view key, float value, int decimals = 2)
{
    out += "  \"";
    out += key;
    out += "\": ";
    appendNumber(out, value, decimals);
    out += ",\n";
}

template <std::size_t N> void appendArray(std::string& out, std::string_view key, const std::array<float, N>& values)
{
    out += "  \"";
    out += key;
    out += "\": [";
    for (std::size_t i = 0; i < N; ++i) {
        out += i == 0 ? "" : ", ";
        appendNumber(out, values[i], 2);
    }
    out += "],\n";
}

[[nodiscard]] bool finiteFigure(float v)
{
    return std::isfinite(v);
}

// Every figure of the report was measured (none is NaN) and every scenario passed.
[[nodiscard]] bool allMeasuredAndPassed(const HandlingReport& r)
{
    const std::array<float, 15> figures = {r.zeroTo95PctS,  r.brakeDistance20M, r.reverseTopSpeed, r.turnRadius10M,
                                           r.turnRadius20M, r.slip10,           r.slip20,          r.driftStartSpeed,
                                           r.drop3mSettleS, r.drop3mBounceM,    r.pileUpResolveS,  r.pileUpPeakSpeed,
                                           r.ledgePushM[0], r.ledgePushM[1],    r.usPerTickMean};
    return std::ranges::all_of(figures, finiteFigure) && std::ranges::all_of(r.rampJumpM, finiteFigure) &&
           std::ranges::all_of(r.rampAirS, finiteFigure) && !r.scenarios.empty() &&
           std::ranges::all_of(r.scenarios, [](const auto& scenario) { return scenario.second; });
}

} // namespace

bool passes(const LedgePushRun& r)
{
    return r.finite && bothAlive(r.finalKarts) && r.contactTick >= 0 && r.pushedOff && !r.flipped;
}

bool passes(const WallPinRun& r)
{
    return r.finite && bothAlive(r.finalKarts) && r.contactTick >= 0 && r.pinnedPenetration < kMaxPenetration &&
           r.pusherPenetration < kMaxPenetration && !r.tunnelled && r.maxRise < kMaxRise && r.maxTiltDeg < kMaxTiltDeg;
}

bool passes(const HeadOnRun& r)
{
    return r.finite && bothAlive(r.finalKarts) && r.contactTick >= 0 && !r.tunnelled && r.bumps >= 1 &&
           r.tunnelFixes >= 1 && r.maxPairPenetration < kMaxPenetration;
}

bool passes(const PileUpRun& r, const HandlingDef& h)
{
    return r.finite && std::ranges::all_of(r.finalKarts, activeAndFinite) && r.firstContact >= 0 &&
           r.resolveSeconds <= kPileUpResolveSeconds && r.maxSpeedAfter <= kPileUpSpeedOverTop * h.topSpeed &&
           r.finalPairPenetration < kMaxPenetration;
}

bool sameWhenSeatsSwapped(const LedgePushRun& a, const LedgePushRun& b)
{
    return sameWhenSeatsSwappedImpl(a.finalKarts, a.pairCooldown, a.targetSeat, b.finalKarts, b.pairCooldown,
                                    b.targetSeat);
}

bool sameWhenSeatsSwapped(const WallPinRun& a, const WallPinRun& b)
{
    return sameWhenSeatsSwappedImpl(a.finalKarts, a.pairCooldown, a.pinnedSeat, b.finalKarts, b.pairCooldown,
                                    b.pinnedSeat);
}

bool sameWhenSeatsPermuted(const PileUpRun& a, std::span<const uint8_t, kMaxKarts> seatsA, const PileUpRun& b,
                           std::span<const uint8_t, kMaxKarts> seatsB)
{
    if (!isPermutationOfSeats(seatsA) || !isPermutationOfSeats(seatsB) || std::ranges::equal(seatsA, seatsB)) {
        return false;
    }
    bool same =
        std::ranges::all_of(a.finalKarts, activeAndFinite) && std::ranges::all_of(b.finalKarts, activeAndFinite);
    for (std::size_t id = 0; id < kMaxKarts; ++id) {
        same = same && sameBytes(a.finalKarts[seatsA[id]], b.finalKarts[seatsB[id]]);
        for (std::size_t other = 0; other < kMaxKarts; ++other) {
            same = same && a.pairCooldown[seatsA[id]][seatsA[other]] == b.pairCooldown[seatsB[id]][seatsB[other]];
        }
    }
    return same;
}

HandlingReport runHandlingMeasurements(std::shared_ptr<const PhysicsWorld> world, const HandlingDef& h)
{
    // The measurements below do arithmetic of their own on the kart's state (the radius, the slip), which is only the
    // same on every peer in the simulation's floating-point state (ADR-002 rule 4).
    const core::ScopedSimFpState fpState;
    HandlingReport report;
    measureHandling(world, h, report);
    const Runner run{world, h, report};
    runOneKartScenarios(run);
    runMultiKartScenarios(run);
    report.usPerTickMean = meanMicrosecondsPerTick(world, h);
    return report;
}

std::string toJson(const HandlingReport& r, bool includeTiming)
{
    std::string out = "{\n";
    appendField(out, "zero_to_95pct_s", r.zeroTo95PctS);
    appendField(out, "brake_distance_20_m", r.brakeDistance20M);
    appendField(out, "reverse_top_speed_ms", r.reverseTopSpeed);
    appendField(out, "turn_radius_10_m", r.turnRadius10M);
    appendField(out, "turn_radius_20_m", r.turnRadius20M);
    appendField(out, "slip_10", r.slip10, 3);
    appendField(out, "slip_20", r.slip20, 3);
    appendField(out, "drift_start_speed_ms", r.driftStartSpeed);
    appendArray(out, "ramp_jump_m", r.rampJumpM);
    appendArray(out, "ramp_air_s", r.rampAirS);
    appendArray(out, "ledge_push_m", r.ledgePushM);
    appendField(out, "drop_3m_settle_s", r.drop3mSettleS);
    appendField(out, "drop_3m_bounce_m", r.drop3mBounceM);
    appendField(out, "pile_up_resolve_s", r.pileUpResolveS);
    appendField(out, "pile_up_peak_speed_ms", r.pileUpPeakSpeed);
    out += "  \"scenarios\": [";
    for (std::size_t i = 0; i < r.scenarios.size(); ++i) {
        out += i == 0 ? "\n    {\"name\": " : ",\n    {\"name\": ";
        appendString(out, r.scenarios[i].first);
        out += r.scenarios[i].second ? ", \"pass\": true}" : ", \"pass\": false}";
    }
    out += r.scenarios.empty() ? "]" : "\n  ]";
    if (includeTiming) {
        out += ",\n  \"us_per_tick\": ";
        appendNumber(out, r.usPerTickMean, 2);
    }
    out += "\n}\n";
    return out;
}

int runHandlingTool(std::span<const std::string_view> args, const HandlingDef& h, std::string& out,
                    HandlingReport* measured)
{
    out.clear();
    bool includeTiming = true;
    for (const std::string_view arg : args) {
        if (arg != "--no-timing") {
            KR_LOG_ERROR("--handling-test: unknown argument '%.*s' (usage: --handling-test [--no-timing])",
                         static_cast<int>(arg.size()), arg.data());
            return 2;
        }
        includeTiming = false;
    }
    // One world for every run, built here on the calling thread; the runners are pure, so back to back is fine.
    const auto world = std::make_shared<const PhysicsWorld>(provingGrounds(), h);
    const HandlingReport report = runHandlingMeasurements(world, h);
    out = toJson(report, includeTiming);
    if (measured != nullptr) {
        *measured = report;
    }
    return allMeasuredAndPassed(report) ? 0 : 1;
}

int runHandlingTest(std::span<const std::string_view> args)
{
    std::string json;
    const int exitCode = runHandlingTool(args, HandlingDef{}, json);
    if (std::fwrite(json.data(), 1, json.size(), stdout) != json.size()) {
        KR_LOG_ERROR("--handling-test: cannot write the JSON to standard output");
        return 1;
    }
    return exitCode;
}

} // namespace kr::sim
