// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The client's presentation side (M2 Task 4): the render alpha from the tick clock, and the interpolated, smoothed
// render poses (D9, D10, ADR-004's numbers); and the backward resync that must leave alone the events it moves the
// clock back across (N2 of the M1 net review). Every client case runs the real client against ClientTestRig's fake
// server, over a loopback link in virtual time, pumped every millisecond.
#include "core/Pose.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "net/client/EventLedger.hpp"
#include "net/client/PredictedClient.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "support/ClientTestRig.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <initializer_list>
#include <set>
#include <vector>

using namespace kr::net;
using kr::core::Pose;
using kr::core::Quat;
using kr::core::Vec3;
using kr::sim::EventKind;
using kr::sim::SimEvent;
using kr::sim::Tick;
using kr::sim::WorldState;

using namespace kr::test::client;

namespace {

constexpr std::array<uint8_t, 3> kSeats{0, kSeat, 4}; // the occupied ones

[[nodiscard]] float distance(Vec3 a, Vec3 b)
{
    return kr::core::length(a - b);
}

[[nodiscard]] bool same(const Pose& a, const Pose& b)
{
    return a.position == b.position && a.rotation.x == b.rotation.x && a.rotation.y == b.rotation.y &&
           a.rotation.z == b.rotation.z && a.rotation.w == b.rotation.w;
}

[[nodiscard]] float norm(Quat q)
{
    return std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
}

[[nodiscard]] Quat yaw(float radians)
{
    return {0.0f, std::sin(radians / 2), 0.0f, std::cos(radians / 2)};
}

// The keys the ledger has played and neither confirmed nor cancelled since.
[[nodiscard]] std::set<SimEvent> openKeys(const std::vector<LedgerAction>& actions)
{
    std::set<SimEvent> keys;
    for (const LedgerAction& a : actions) {
        if (a.kind == LedgerActionKind::Play) {
            keys.insert(a.event);
        } else {
            keys.erase(a.event);
        }
    }
    return keys;
}

// At rate 1 the client's ticks are phase-locked to the snapshots' arrival (its clock started at the first one), so a
// correction would always land in a pump that also runs a tick. A few slow ticks (a reported lead of 4: rate 0.96)
// move the client's ticks a few milliseconds later, and the snapshots then arrive between them.
void moveTicksOffSnapshots(Rig& rig)
{
    rig.run(1'000'000);
    REQUIRE(rig.client.synced());
    rig.server.lead = [](Tick, int8_t) { return int8_t{4}; };
    rig.run(100'000);
    rig.server.lead = {};
}

} // namespace

TEST_SUITE("net/client-presentation") {
TEST_CASE("renderAlpha: 0 until synced, then how far the clock is through its last tick, clamped at 1 when overdue")
{
    Rig rig(0);
    rig.pumpOnce();
    CHECK(rig.client.renderAlpha(rig.clock.nowUs()) == 0.0f);
    rig.run(500'000);
    REQUIRE(rig.client.synced());

    const Tick before = rig.client.predictedTick();
    for (int i = 0; i < 40 && rig.client.predictedTick() == before; ++i) {
        rig.pumpOnce();
    }
    REQUIRE(rig.client.predictedTick() == before + 1);
    const int64_t now = rig.clock.nowUs();
    const double tickUs = 1e6 / (kr::sim::kTickHz * static_cast<double>(rig.client.rate()));
    // The tick started after the previous pump, a millisecond ago, and no later than this one: 0 at its start.
    CHECK(rig.client.renderAlpha(now - kMs) == 0.0f);
    const auto atPump = static_cast<double>(rig.client.renderAlpha(now));
    CHECK(atPump >= 0.0);
    CHECK(atPump <= kMs / tickUs + 1e-4);
    // Halfway through it, 0.5.
    CHECK(rig.client.renderAlpha(now + static_cast<int64_t>(tickUs / 2)) ==
          doctest::Approx(atPump + 0.5).epsilon(1e-3));
    // Overdue: the next tick has started, and no pump has run it yet.
    rig.clock.advanceUs(20 * kMs);
    CHECK(rig.client.renderAlpha(rig.clock.nowUs()) == 1.0f);
    rig.pumpOnce();
    CHECK(rig.client.renderAlpha(rig.clock.nowUs()) < 1.0f);
}

TEST_CASE("renderPose: alpha 0 is the previous tick's smoothed pose, alpha 1 the newest, and 0.5 halfway between")
{
    Rig rig(0);
    rig.run(1'000'000);
    REQUIRE(rig.client.synced());

    // A pump that runs one tick and corrects nothing.
    std::array<Vec3, kr::sim::kMaxKarts> drawn{};
    bool found = false;
    for (int i = 0; i < 200 && !found; ++i) {
        const Tick tick = rig.client.predictedTick();
        const uint32_t corrections = rig.client.stats().corrections;
        for (const uint8_t seat : kSeats) {
            drawn[seat] = rig.client.renderPosition(seat);
        }
        rig.pumpOnce();
        found = rig.client.predictedTick() == tick + 1 && rig.client.stats().corrections == corrections;
    }
    REQUIRE(found);

    for (const uint8_t seat : kSeats) {
        CAPTURE(static_cast<int>(seat));
        const Pose from = rig.client.renderPose(seat, 0.0f);
        const Pose to = rig.client.renderPose(seat, 1.0f);
        const Pose half = rig.client.renderPose(seat, 0.5f);
        CHECK(from.position == drawn[seat]);
        CHECK(to.position == rig.client.renderPosition(seat));
        CHECK(distance(to.position, from.position) > 0.01f); // the kart drives, so the blend is not trivial
        CHECK(distance(half.position, (from.position + to.position) * 0.5f) < 1e-4f);

        const Quat simRotation = kr::core::normalized(rig.client.predicted().karts[seat].orientation);
        CHECK(same(to, Pose{to.position, simRotation}));
        CHECK(norm(half.rotation) == doctest::Approx(1.0).epsilon(1e-5));
    }
}

TEST_CASE("a smoothed correction leaves renderPose(s, alpha) where it was, for every alpha, across a correcting pump "
          "that runs no tick")
{
    // Every alpha, not just 1: a correction that also snapped the previous pose would leave alpha 1 alone (review I1).
    constexpr std::array<float, 3> kAlphas{0.0f, 0.5f, 1.0f};
    Rig rig;
    // The server shifts the client's kart by 0.5 m every 20 ticks: each one a correction between 0.1 and 2 m.
    rig.server.tamper = [](WorldState& w, Tick t) {
        if (t >= 90 && t % 20 == 0) {
            w.karts[kSeat].position.x += 0.5f;
        }
    };
    moveTicksOffSnapshots(rig);
    int checked = 0;
    for (int i = 0; i < 6'000; ++i) {
        const Tick tick = rig.client.predictedTick();
        const uint32_t corrections = rig.client.stats().corrections;
        std::array<Vec3, kAlphas.size()> drawn{};
        for (size_t k = 0; k < kAlphas.size(); ++k) {
            drawn[k] = rig.client.renderPose(kSeat, kAlphas[k]).position;
        }
        const Vec3 simulated = rig.client.predicted().karts[kSeat].position;
        rig.pumpOnce();
        const float jump = distance(rig.client.predicted().karts[kSeat].position, simulated);
        if (rig.client.stats().corrections == corrections || rig.client.predictedTick() != tick || jump < 0.2f) {
            continue;
        }
        CAPTURE(jump);
        for (size_t k = 0; k < kAlphas.size(); ++k) {
            CAPTURE(kAlphas[k]);
            CHECK(distance(rig.client.renderPose(kSeat, kAlphas[k]).position, drawn[k]) < 1e-4f);
        }
        ++checked;
    }
    CHECK(checked >= 3);
}

TEST_CASE("a kart moved 100 m between two ticks is drawn at its new pose, whatever the alpha")
{
    Rig rig;
    moveTicksOffSnapshots(rig);
    // The server lifts seat 0 by 100 m at liftAt. A tick run in the same pump after the correction would make the
    // jump an older tick's, so then it lifts the kart again.
    Tick liftAt = rig.server.tick() + 10;
    rig.server.tamper = [&liftAt](WorldState& w, Tick t) {
        if (t == liftAt) {
            w.karts[0].position.y += 100.0f;
        }
    };
    bool checked = false;
    for (int i = 0; i < 20'000 && !checked; ++i) {
        const Tick tick = rig.client.predictedTick();
        const Vec3 drawn = rig.client.renderPosition(0);
        rig.pumpOnce();
        if (distance(rig.client.renderPosition(0), drawn) < 50.0f) {
            continue;
        }
        if (rig.client.predictedTick() != tick) {
            liftAt = rig.server.tick() + 10;
            continue;
        }
        const Pose now = rig.client.renderPose(0, 1.0f);
        CHECK(now.position == rig.client.renderPosition(0));
        CHECK(distance(now.position, drawn) > 50.0f);
        for (const float alpha : {0.0f, 0.5f, 1.0f}) {
            CAPTURE(alpha);
            CHECK(same(rig.client.renderPose(0, alpha), now));
        }
        checked = true;
    }
    REQUIRE(checked);
}

TEST_CASE("interpolatePose blends rotations on the shorter arc: q and -q are one rotation, and the result is unit")
{
    const Quat q = yaw(0.6f);
    const Quat minusQ{-q.x, -q.y, -q.z, -q.w};
    const Pose a{{1.0f, 0.0f, 0.0f}, q};
    const Pose b{{2.0f, 0.0f, 0.0f}, minusQ};
    const Pose half = interpolatePose(a, b, 0.5f);
    CHECK(half.position.x == doctest::Approx(1.5));
    CHECK(norm(half.rotation) == doctest::Approx(1.0).epsilon(1e-6));
    // The same rotation as q: q and -q are 0 degrees apart, never 360.
    const Vec3 forward = kr::core::rotate(half.rotation, Vec3{0.0f, 0.0f, 1.0f});
    CHECK(distance(forward, kr::core::rotate(q, Vec3{0.0f, 0.0f, 1.0f})) < 1e-5f);

    // 0.6 rad to 1.0 rad given as its negative: halfway is 0.8 rad, not the long way round.
    const Quat to = yaw(1.0f);
    const Pose c = interpolatePose(a, Pose{a.position, Quat{-to.x, -to.y, -to.z, -to.w}}, 0.5f);
    CHECK(norm(c.rotation) == doctest::Approx(1.0).epsilon(1e-6));
    CHECK(distance(kr::core::rotate(c.rotation, Vec3{0.0f, 0.0f, 1.0f}),
                   kr::core::rotate(yaw(0.8f), Vec3{0.0f, 0.0f, 1.0f})) < 1e-5f);
}

TEST_CASE("renderPose: a seat out of range, or an empty one, gives the identity pose")
{
    Rig rig(0);
    rig.run(500'000);
    REQUIRE(rig.client.synced());
    const Pose identity{};
    CHECK(same(rig.client.renderPose(kr::sim::kMaxKarts, 0.5f), identity));
    CHECK(same(rig.client.renderPose(255, 1.0f), identity));
    CHECK(same(rig.client.renderPose(1, 0.5f), identity)); // seat 1 is empty
    CHECK_FALSE(same(rig.client.renderPose(kSeat, 0.5f), identity));
}

TEST_CASE("a resync after a stall snaps: previous and current are one pose, and alpha is 0, until the next tick")
{
    Rig rig;
    rig.run(1'500'000);
    REQUIRE(rig.client.synced());
    // The resync lands within 2 m of the old prediction, so only previous == current, not the snap distance, makes
    // alpha 0 draw the new pose.
    rig.server.pause();
    rig.clock.advanceUs(2'000'000);
    rig.server.resume();
    rig.client.pump();
    REQUIRE(rig.client.stats().resyncs == 1);
    CHECK(rig.client.renderAlpha(rig.clock.nowUs()) == 0.0f);
    for (const uint8_t seat : kSeats) {
        CAPTURE(static_cast<int>(seat));
        CHECK(same(rig.client.renderPose(seat, 0.0f), rig.client.renderPose(seat, 1.0f)));
        CHECK(rig.client.renderPose(seat, 1.0f).position == rig.client.renderPosition(seat));
    }
}

TEST_CASE("N2: a backward resync leaves alone the events it moves the clock back across: no Cancel, no second Play")
{
    Rig rig(0); // an instant link: the server confirms nothing ahead of its own tick
    rig.run(1'500'000);
    // A client told it is late runs 5% fast, and ends up well ahead of where its SRTT puts it.
    rig.server.lead = [](Tick, int8_t) { return int8_t{-1}; };
    rig.run(3'000'000);
    // Wait for a rocket just predicted (the rig's own taps fire every 15 ticks), so that its key lies in the ticks the
    // resync takes the clock back across.
    const auto fresh = [&rig] {
        const std::set<SimEvent> open = openKeys(rig.actions);
        return std::ranges::any_of(open, [&rig](const SimEvent& e) {
            return e.kind == EventKind::EntitySpawned && e.tick + 2 >= rig.client.predictedTick();
        });
    };
    for (int i = 0; i < 100 && !fresh(); ++i) {
        rig.pumpOnce();
    }
    REQUIRE(fresh());

    rig.server.lead = [](Tick, int8_t) { return int8_t{20}; };
    Tick oldPresent = 0;
    std::set<SimEvent> openBefore;
    size_t actionsBefore = 0;
    for (int i = 0; i < 200 && rig.client.stats().resyncs == 0; ++i) {
        oldPresent = rig.client.predictedTick();
        openBefore = openKeys(rig.actions);
        actionsBefore = rig.actions.size();
        rig.pumpOnce();
    }
    REQUIRE(rig.client.stats().resyncs == 1);
    rig.server.lead = {};
    const Tick first = rig.client.predictedTick();
    REQUIRE(first < oldPresent);

    // Without an unconfirmed prediction in [first, oldPresent) as the resync runs, this case would prove nothing.
    std::set<SimEvent> crossed;
    for (const SimEvent& e : openBefore) {
        if (e.tick >= first && e.tick < oldPresent) {
            crossed.insert(e);
        }
    }
    for (size_t i = actionsBefore; i < rig.actions.size(); ++i) {
        if (rig.actions[i].kind == LedgerActionKind::Confirm) {
            crossed.erase(rig.actions[i].event); // confirmed by the resync pump's own snapshot, before the resync
        }
    }
    REQUIRE_FALSE(crossed.empty());

    // A correction while the clock is still behind its old present: its replay must leave those keys alone too.
    const Tick nudgeAt = rig.server.tick();
    rig.server.tamper = [nudgeAt](WorldState& w, Tick t) {
        if (t == nudgeAt) {
            w.karts[0].position.x += 0.5f;
        }
    };
    const uint32_t corrections = rig.client.stats().corrections;
    Tick correctedAt = 0;
    for (int i = 0; i < 3'000 && rig.client.predictedTick() < first + 60; ++i) {
        const Tick present = rig.client.predictedTick();
        rig.pumpOnce();
        if (correctedAt == 0 && rig.client.stats().corrections > corrections) {
            correctedAt = present;
        }
    }
    REQUIRE(rig.client.predictedTick() >= first + 60);
    REQUIRE(correctedAt != 0);
    REQUIRE(std::ranges::any_of(crossed, [correctedAt](const SimEvent& e) { return e.tick >= correctedAt; }));
    CHECK(rig.client.stats().resyncs == 1);

    // From the resync pump on: no key crossed is cancelled, no key is cancelled and then played, and every Play is the
    // first its key ever had.
    std::set<SimEvent> played, cancelled;
    for (size_t i = 0; i < actionsBefore; ++i) {
        if (rig.actions[i].kind == LedgerActionKind::Play) {
            played.insert(rig.actions[i].event);
        }
    }
    for (size_t i = actionsBefore; i < rig.actions.size(); ++i) {
        const LedgerAction& a = rig.actions[i];
        CAPTURE(a.event.tick);
        CAPTURE(static_cast<int>(a.event.kind));
        if (a.kind == LedgerActionKind::Cancel) {
            CHECK_FALSE(crossed.contains(a.event));
            cancelled.insert(a.event);
        } else if (a.kind == LedgerActionKind::Play) {
            CHECK_FALSE(cancelled.contains(a.event));
            CHECK(played.insert(a.event).second);
        }
    }
}
} // TEST_SUITE("net/client-presentation")
