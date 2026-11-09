// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The server's per-client event outbox (Task 9b, ADR-004 "repeated until acknowledged"): an event goes out once,
// is resent only when its snapshot's ack is overdue, can be deferred when a snapshot has no room, and is bounded.
// The last case runs the whole loop over a lossy 150 ms link and gates the capacity the netcode relies on.
#include "net/server/EventOutbox.hpp"

#include "core/Rng.hpp"
#include "sim/Events.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <doctest/doctest.h>
#include <vector>

using namespace kr::net;
using kr::sim::EventKind;
using kr::sim::SimEvent;
using kr::sim::Tick;

namespace {

// One tick in microseconds, as the spec's lead and RTT arithmetic rounds it. A snapshot is every second tick.
constexpr int64_t kTickUs = 16'667;
constexpr int64_t kSnapshotUs = 2 * kTickUs;

// Every field of the event but its tick is fixed, and id is its entity, so that ids tell events apart and order them.
SimEvent makeEvent(Tick tick, uint32_t id)
{
    SimEvent e;
    e.tick = tick;
    e.kind = EventKind::KartBump;
    e.seatA = 0;
    e.entity = id;
    return e;
}

// What one dueEvents call returned.
struct Due {
    std::array<SimEvent, kMaxEventsPerSnapshot> events{};
    int count = 0;

    [[nodiscard]] std::vector<uint32_t> ids() const
    {
        std::vector<uint32_t> result;
        for (int i = 0; i < count; ++i)
            result.push_back(events[static_cast<size_t>(i)].entity);
        return result;
    }
};

Due dueAt(EventOutbox& box, Tick snapshot, int64_t nowUs)
{
    Due d;
    d.count = box.dueEvents(snapshot, nowUs, d.events);
    return d;
}

std::vector<uint32_t> range(uint32_t first, uint32_t last)
{
    std::vector<uint32_t> result;
    for (uint32_t i = first; i <= last; ++i)
        result.push_back(i);
    return result;
}

// The result of one deterministic run of the outbox over a lossy link (the last case).
struct LinkRun {
    size_t highWater = 0;
    uint32_t overflow = 0;
    uint32_t resent = 0;
    size_t pushed = 0;
    size_t receivedByClient = 0;
    size_t acked = 0;
    size_t finalPending = 0;
    bool pendingMatchedModel = true;
    int64_t maxClientLatencyUs = 0; // an event's tick to the first snapshot that carried it reaching the client
    int64_t maxAckLatencyUs = 0;    // an event's tick to the ack that retires it reaching the server
};

// 8 events per tick for `seconds`, a snapshot every 2 ticks, 75 ms each way, and each snapshot and each ack lost with
// probability 2%, then a quiet tail so that every event can finish. The model beside the outbox (who received what,
// whose ack arrived) is rebuilt from the same snapshots, so that pending() is checked against it on every tick.
LinkRun runLossyLink(uint64_t seed, int seconds)
{
    constexpr int kEventsPerTick = 8;
    constexpr int64_t kOneWayUs = 75'000;
    constexpr int kTailTicks = 240;
    const int produceTicks = seconds * 60;

    struct Ack {
        int64_t arrivalUs;
        Tick snapshot;
    };
    struct Sent {
        int64_t tickUs;
        int64_t clientUs = -1;
        int64_t ackUs = -1;
    };

    EventOutbox box;
    kr::core::Rng rng(seed, 54);
    std::deque<Ack> acks;                       // arrival order, because the delay is fixed
    std::vector<Sent> events;                   // by id
    std::vector<std::vector<uint32_t>> carried; // by snapshot tick / 2: the ids that snapshot carried
    LinkRun run;
    std::array<SimEvent, kMaxEventsPerSnapshot> buffer{};

    for (int k = 0; k < produceTicks + kTailTicks; ++k) {
        const int64_t nowUs = k * kTickUs;
        while (!acks.empty() && acks.front().arrivalUs <= nowUs) {
            const Ack ack = acks.front();
            acks.pop_front();
            box.onAck(ack.snapshot, ack.arrivalUs);
            for (const uint32_t id : carried[ack.snapshot / 2]) {
                if (events[id].ackUs < 0) {
                    events[id].ackUs = ack.arrivalUs;
                    ++run.acked;
                }
            }
        }
        if (k < produceTicks) {
            for (int i = 0; i < kEventsPerTick; ++i) {
                box.push(makeEvent(static_cast<Tick>(k), static_cast<uint32_t>(events.size())));
                events.push_back(Sent{nowUs});
            }
        }
        run.pendingMatchedModel = run.pendingMatchedModel && box.pending() == events.size() - run.acked;

        if (k % 2 == 0) {
            const int n = box.dueEvents(static_cast<Tick>(k), nowUs, buffer);
            box.markSent(static_cast<Tick>(k), nowUs, n);
            carried.emplace_back();
            for (int i = 0; i < n; ++i)
                carried.back().push_back(buffer[static_cast<size_t>(i)].entity);
            const bool snapshotLost = rng.nextBelow(50) == 0;
            const bool ackLost = rng.nextBelow(50) == 0;
            if (!snapshotLost) {
                for (const uint32_t id : carried.back()) {
                    if (events[id].clientUs < 0)
                        events[id].clientUs = nowUs + kOneWayUs;
                }
                if (!ackLost)
                    acks.push_back(Ack{nowUs + 2 * kOneWayUs, static_cast<Tick>(k)});
            }
        }
    }

    run.highWater = box.pendingHighWater();
    run.overflow = box.overflow();
    run.resent = box.resent();
    run.finalPending = box.pending();
    run.pushed = events.size();
    for (const Sent& e : events) {
        if (e.clientUs >= 0) {
            ++run.receivedByClient;
            run.maxClientLatencyUs = std::max(run.maxClientLatencyUs, e.clientUs - e.tickUs);
        }
        if (e.ackUs >= 0)
            run.maxAckLatencyUs = std::max(run.maxAckLatencyUs, e.ackUs - e.tickUs);
    }
    return run;
}

} // namespace

TEST_SUITE("net/events") {
TEST_CASE("the outbox's numbers are the plan's")
{
    CHECK(kMaxEventsPerSnapshot == 32);
    CHECK(kOutboxCapacity == 256);
    CHECK(kOutboxHighWaterGate == 192);
    CHECK(kResendSlackUs == 33'334);
    CHECK(kInitialRttUs == 250'000);

    const EventOutbox fresh;
    CHECK(fresh.pending() == 0);
    CHECK(fresh.overflow() == 0);
    CHECK(fresh.resent() == 0);
    CHECK(fresh.pendingHighWater() == 0);
    // Until a first sample arrives the timeout is the initial guess plus two ticks.
    CHECK(fresh.resendTimeoutUs() == kInitialRttUs + kResendSlackUs);
}

TEST_CASE("an event is sent once: it is not due again while its timeout runs")
{
    EventOutbox box;
    const int64_t t10 = 1'000'000;
    box.push(makeEvent(9, 1));

    const Due first = dueAt(box, 10, t10);
    REQUIRE(first.count == 1);
    CHECK(first.events[0] == makeEvent(9, 1));
    // Asking changes nothing: the event is due until it is marked sent.
    CHECK(dueAt(box, 10, t10).count == 1);
    CHECK(box.pending() == 1);

    box.markSent(10, t10, 1);
    CHECK(dueAt(box, 12, t10 + kSnapshotUs).count == 0);
    CHECK(dueAt(box, 14, t10 + 2 * kSnapshotUs).count == 0);
    CHECK(box.pending() == 1); // sent is not delivered
    CHECK(box.resent() == 0);
}

TEST_CASE("deferred events stay first in line, ahead of newer events, and none is lost")
{
    EventOutbox box;
    const int64_t t10 = 1'000'000;
    for (uint32_t id = 0; id < 32; ++id)
        box.push(makeEvent(9, id));
    REQUIRE(dueAt(box, 10, t10).ids() == range(0, 31));

    // The snapshot had room for 10 only.
    box.markSent(10, t10, 10);
    for (uint32_t id = 100; id < 105; ++id)
        box.push(makeEvent(10, id));

    const Due second = dueAt(box, 12, t10 + kSnapshotUs);
    std::vector<uint32_t> expected = range(10, 31);
    for (uint32_t id = 100; id < 105; ++id)
        expected.push_back(id);
    CHECK(second.ids() == expected);
    CHECK(box.pending() == 37);
    CHECK(box.resent() == 0); // deferred events were never sent, so sending them is not a resend

    // A second deferral: more events are due than a snapshot holds, so the surplus waits again.
    box.markSent(12, t10 + kSnapshotUs, 27);
    for (uint32_t id = 105; id < 140; ++id)
        box.push(makeEvent(11, id));
    const Due third = dueAt(box, 14, t10 + 2 * kSnapshotUs);
    CHECK(third.count == kMaxEventsPerSnapshot);
    CHECK(third.ids() == range(105, 136));
    box.markSent(14, t10 + 2 * kSnapshotUs, kMaxEventsPerSnapshot);
    CHECK(dueAt(box, 16, t10 + 3 * kSnapshotUs).ids() == range(137, 139));
}

TEST_CASE("never-sent events go before resends, and a deferred resend stays due")
{
    EventOutbox box;
    const int64_t t0 = 5'000'000;
    box.push(makeEvent(1, 1));
    REQUIRE(dueAt(box, 2, t0).count == 1);
    box.markSent(2, t0, 1);

    // Event 1's timeout has run out when event 2, a newer one, is also due.
    const int64_t late = t0 + box.resendTimeoutUs();
    box.push(makeEvent(30, 2));
    CHECK(dueAt(box, 32, late).ids() == std::vector<uint32_t>{2, 1});

    // The snapshot had room for one: the new event goes, and the resend stays due.
    box.markSent(32, late, 1);
    CHECK(box.resent() == 0);
    CHECK(dueAt(box, 34, late + kSnapshotUs).ids() == std::vector<uint32_t>{1});
    box.markSent(34, late + kSnapshotUs, 1);
    CHECK(box.resent() == 1);
}

TEST_CASE("an event is resent after the timeout, until a snapshot that carried it is acked")
{
    EventOutbox box;
    const int64_t t10 = 2'000'000;
    box.push(makeEvent(9, 1));
    REQUIRE(dueAt(box, 10, t10).count == 1);
    box.markSent(10, t10, 1);

    // No ack yet, so the timeout is the initial RTT plus two ticks. The boundary is inclusive: due once that long has
    // gone by, not due a microsecond earlier.
    const int64_t timeout = kInitialRttUs + kResendSlackUs;
    CHECK(dueAt(box, 26, t10 + timeout - 1).count == 0);
    const Due again = dueAt(box, 27, t10 + timeout);
    REQUIRE(again.count == 1);
    CHECK(again.events[0] == makeEvent(9, 1));

    // A snapshot that carried nothing: its ack delivers nothing.
    box.markSent(27, t10 + timeout, 1);
    CHECK(box.resent() == 1);
    box.markSent(28, t10 + timeout + kTickUs, 0);
    box.onAck(28, t10 + timeout + 100'000);
    CHECK(box.pending() == 1);

    // The ack of the first snapshot that carried it delivers it, though a resend is in flight.
    box.onAck(10, t10 + timeout + 120'000);
    CHECK(box.pending() == 0);
    CHECK(dueAt(box, 40, t10 + 10 * timeout).count == 0);
    CHECK(box.resent() == 1);
}

TEST_CASE("an ack delivers only what its snapshot carried, and an unknown snapshot delivers nothing")
{
    EventOutbox box;
    const int64_t t0 = 1'000'000;
    box.push(makeEvent(1, 1));
    box.push(makeEvent(1, 2));
    REQUIRE(dueAt(box, 2, t0).count == 2);
    box.markSent(2, t0, 1); // only event 1 went out in snapshot 2

    box.onAck(2, t0 + 100'000);
    CHECK(box.pending() == 1); // event 2 was never carried
    box.onAck(99, t0 + 100'000);
    CHECK(box.pending() == 1);
    CHECK(dueAt(box, 4, t0 + kSnapshotUs).ids() == std::vector<uint32_t>{2});
}

TEST_CASE("an event remembers its last four carrying snapshots")
{
    EventOutbox box;
    int64_t now = 1'000'000;
    box.push(makeEvent(1, 1));
    // Five sends, each after the previous timeout, in snapshots 10, 20, 30, 40 and 50.
    for (Tick snapshot = 10; snapshot <= 50; snapshot += 10) {
        REQUIRE(dueAt(box, snapshot, now).count == 1);
        box.markSent(snapshot, now, 1);
        now += kInitialRttUs + kResendSlackUs + 1'000'000;
    }
    CHECK(box.resent() == 4);

    // Snapshot 10 is the fifth most recent carrier: forgotten. Snapshot 20 is the fourth: remembered.
    box.onAck(10, now);
    CHECK(box.pending() == 1);
    box.onAck(20, now);
    CHECK(box.pending() == 0);
}

TEST_CASE("marking an event twice under one snapshot counts that snapshot once among its four")
{
    EventOutbox box;
    int64_t now = 1'000'000;
    box.push(makeEvent(1, 1));
    // Sent in snapshots 10, 20, 30, 30 again, 40 and 50, each after the previous timeout. The second mark of 30 adds no
    // carrier, so the event still remembers 20, 30, 40 and 50. If it counted twice, it would remember 30, 30, 40 and 50
    // and the ack of 20 would deliver nothing.
    for (const Tick snapshot : std::array<Tick, 6>{10, 20, 30, 30, 40, 50}) {
        REQUIRE(dueAt(box, snapshot, now).count == 1);
        box.markSent(snapshot, now, 1);
        now += kInitialRttUs + kResendSlackUs + 1'000'000;
    }
    box.onAck(10, now); // the fifth most recent carrier: forgotten
    CHECK(box.pending() == 1);
    box.onAck(20, now);
    CHECK(box.pending() == 0);
}

TEST_CASE("the round-trip time is learnt from the first ack of each snapshot")
{
    EventOutbox box;
    int64_t now = 10'000'000;
    CHECK(box.resendTimeoutUs() == 283'334);

    box.push(makeEvent(9, 1));
    REQUIRE(dueAt(box, 10, now).count == 1);
    box.markSent(10, now, 1);
    // The first sample replaces the 250 ms guess, it is not averaged with it.
    box.onAck(10, now + 150'000);
    CHECK(box.resendTimeoutUs() == 183'334);

    // The same snapshot acked again adds no sample, however late.
    box.onAck(10, now + 900'000);
    CHECK(box.resendTimeoutUs() == 183'334);
    // So does an ack for a snapshot nobody sent.
    box.onAck(77, now + 950'000);
    CHECK(box.resendTimeoutUs() == 183'334);

    // 20 more acks at the same delay keep it where it is.
    for (Tick snapshot = 12; snapshot < 12 + 2 * 20; snapshot += 2) {
        now += kSnapshotUs;
        box.push(makeEvent(snapshot - 1, snapshot));
        const Due d = dueAt(box, snapshot, now);
        box.markSent(snapshot, now, d.count);
        box.onAck(snapshot, now + 150'000);
    }
    CHECK(std::abs(box.resendTimeoutUs() - 183'334) <= 5'000);
    CHECK(box.pending() == 0);
}

TEST_CASE("the round-trip estimate moves by an eighth of each later sample")
{
    EventOutbox box;
    const int64_t t0 = 1'000'000;
    box.markSent(10, t0, 0); // a snapshot that carried no event is still a sample
    box.onAck(10, t0 + 150'000);
    CHECK(box.resendTimeoutUs() == 183'334);

    box.markSent(12, t0 + kSnapshotUs, 0);
    box.onAck(12, t0 + kSnapshotUs + 230'000); // 230 ms: 150 + (230 - 150) / 8 = 160 ms
    CHECK(box.resendTimeoutUs() == 160'000 + kResendSlackUs);

    box.markSent(14, t0 + 2 * kSnapshotUs, 0);
    box.onAck(14, t0 + 2 * kSnapshotUs + 80'000); // 80 ms: 160 + (80 - 160) / 8 = 150 ms
    CHECK(box.resendTimeoutUs() == 150'000 + kResendSlackUs);

    // An ack that appears to come before its snapshot (a clock stepped back) counts as 0 ms, never negative.
    box.markSent(16, t0 + 3 * kSnapshotUs, 0);
    box.onAck(16, t0 + 3 * kSnapshotUs - 5'000);
    CHECK(box.resendTimeoutUs() == 150'000 - 150'000 / 8 + kResendSlackUs);
}

TEST_CASE("a shorter timeout resends sooner")
{
    EventOutbox box;
    const int64_t t0 = 1'000'000;
    box.push(makeEvent(1, 1));
    box.push(makeEvent(1, 2));
    REQUIRE(dueAt(box, 2, t0).count == 2);
    box.markSent(2, t0, 1); // event 1 only; the snapshot's ack teaches the RTT
    box.onAck(2, t0 + 100'000);
    CHECK(box.resendTimeoutUs() == 133'334);

    // The ack delivered event 1; event 2 goes out in snapshot 4, and is resent on the new, shorter timeout.
    REQUIRE(dueAt(box, 4, t0 + kSnapshotUs).ids() == std::vector<uint32_t>{2});
    box.markSent(4, t0 + kSnapshotUs, 1);
    CHECK(dueAt(box, 8, t0 + kSnapshotUs + 133'333).count == 0);
    CHECK(dueAt(box, 8, t0 + kSnapshotUs + 133'334).ids() == std::vector<uint32_t>{2});
}

TEST_CASE("the outbox is bounded: a full one drops its oldest events and counts them")
{
    EventOutbox box;
    for (uint32_t id = 0; id < 300; ++id)
        box.push(makeEvent(id / 8, id));
    CHECK(box.pending() == 256);
    CHECK(box.overflow() == 44);
    CHECK(box.pendingHighWater() == 256);

    // Drain it, 32 at a time: what is left is exactly the newest 256, in order.
    std::vector<uint32_t> drained;
    int64_t now = 1'000'000;
    for (Tick snapshot = 40; snapshot < 40 + 2 * 8; snapshot += 2) {
        const Due d = dueAt(box, snapshot, now);
        CHECK(d.count == kMaxEventsPerSnapshot);
        for (const uint32_t id : d.ids())
            drained.push_back(id);
        box.markSent(snapshot, now, d.count);
        now += kSnapshotUs;
    }
    CHECK(drained == range(44, 299));
    CHECK(dueAt(box, 56, now).count == 0);
}

TEST_CASE("a push or an ack between dueEvents and markSent does not move the marks")
{
    EventOutbox box;
    const int64_t t0 = 1'000'000;
    for (uint32_t id = 0; id < kOutboxCapacity; ++id)
        box.push(makeEvent(1, id));
    REQUIRE(dueAt(box, 2, t0).ids() == range(0, 31));

    // The push drops event 0, the oldest, which is one of the 32 just handed out.
    box.push(makeEvent(2, 256));
    CHECK(box.overflow() == 1);
    box.markSent(2, t0, kMaxEventsPerSnapshot);

    // Events 1 to 31 went out; event 32 never did, even though it now sits where event 31 was.
    CHECK(dueAt(box, 4, t0 + kSnapshotUs).ids() == range(32, 63));
}

TEST_CASE("an event too old for the wire's 10-bit age is dropped as overflow")
{
    EventOutbox box;
    const int64_t t0 = 1'000'000;
    box.push(makeEvent(100, 1));
    box.push(makeEvent(101, 2));

    // 1,023 ticks is the oldest age the wire can say.
    CHECK(dueAt(box, 100 + 1'023, t0).ids() == std::vector<uint32_t>{1, 2});
    CHECK(box.overflow() == 0);
    CHECK(box.pending() == 2);

    // One tick later event 1 is 1,024 ticks old.
    CHECK(dueAt(box, 100 + 1'024, t0).ids() == std::vector<uint32_t>{2});
    CHECK(box.overflow() == 1);
    CHECK(box.pending() == 1);
    CHECK(dueAt(box, 100 + 1'025, t0).count == 0);
    CHECK(box.overflow() == 2);
    CHECK(box.pending() == 0);
}

TEST_CASE("an event that was sent and never acked is dropped when it gets too old, not resent")
{
    EventOutbox box;
    const int64_t t0 = 1'000'000;
    box.push(makeEvent(100, 1));
    REQUIRE(dueAt(box, 102, t0).count == 1);
    box.markSent(102, t0, 1);

    // The timeout ran out long ago, but the wire cannot carry its age any more.
    CHECK(dueAt(box, 100 + 1'024, t0 + 100'000'000).count == 0);
    CHECK(box.overflow() == 1);
    CHECK(box.pending() == 0);
    CHECK(box.resent() == 0);
}

TEST_CASE("an event stamped after the snapshot is not mistaken for an old one")
{
    EventOutbox box;
    box.push(makeEvent(50, 1));
    CHECK(dueAt(box, 40, 1'000'000).ids() == std::vector<uint32_t>{1});
    CHECK(box.overflow() == 0);
}

TEST_CASE("clear forgets every pending event and the round-trip time, but not the counters")
{
    EventOutbox box;
    const int64_t t0 = 1'000'000;
    for (uint32_t id = 0; id < 257; ++id)
        box.push(makeEvent(1, id));
    REQUIRE(dueAt(box, 2, t0).count == kMaxEventsPerSnapshot);
    box.markSent(2, t0, kMaxEventsPerSnapshot);
    box.onAck(2, t0 + 150'000);
    REQUIRE(box.resendTimeoutUs() == 183'334);
    REQUIRE(box.overflow() == 1);
    // A snapshot that was marked and never acked: its record must go with the clear, or its late ack would be a sample.
    box.markSent(4, t0 + 1, 0);

    box.clear();
    CHECK(box.pending() == 0);
    CHECK(dueAt(box, 4, t0 + 10'000'000).count == 0);
    // The next client's link is unknown, so the estimate starts over.
    CHECK(box.resendTimeoutUs() == kInitialRttUs + kResendSlackUs);
    // A gate that reads these after a client left must still see what happened.
    CHECK(box.overflow() == 1);
    CHECK(box.pendingHighWater() == 256);

    // Acks and marks that arrive for the old client's snapshots change nothing: the ack of snapshot 4, which was only
    // marked, gives no round-trip sample (20 s later, it would put the timeout at about 20 s).
    box.onAck(2, t0 + 20'000'000);
    box.onAck(4, t0 + 20'000'000);
    CHECK(box.resendTimeoutUs() == kInitialRttUs + kResendSlackUs);
    box.markSent(4, t0 + 20'000'000, kMaxEventsPerSnapshot);
    CHECK(box.pending() == 0);
    CHECK(box.resendTimeoutUs() == kInitialRttUs + kResendSlackUs);
    CHECK(box.resent() == 0);

    // And it works again afterwards.
    box.push(makeEvent(5, 7));
    CHECK(dueAt(box, 6, t0 + 30'000'000).ids() == std::vector<uint32_t>{7});
}

TEST_CASE("markSent never counts more events than dueEvents handed out")
{
    EventOutbox box;
    const int64_t t0 = 1'000'000;
    box.push(makeEvent(1, 1));
    box.push(makeEvent(1, 2));
    REQUIRE(dueAt(box, 2, t0).count == 2);
    box.markSent(2, t0, 50); // more than were due: clamped, not read past the end
    CHECK(dueAt(box, 4, t0 + kSnapshotUs).count == 0);

    // A second markSent for the same dueEvents call is a no-op for events.
    box.push(makeEvent(3, 3));
    REQUIRE(dueAt(box, 4, t0 + kSnapshotUs).count == 1);
    box.markSent(4, t0 + kSnapshotUs, 1);
    box.markSent(4, t0 + kSnapshotUs, 1);
    CHECK(box.resent() == 0);
    box.push(makeEvent(4, 4));
    CHECK(dueAt(box, 6, t0 + 2 * kSnapshotUs).ids() == std::vector<uint32_t>{4});
    box.markSent(6, t0 + 2 * kSnapshotUs, -3); // a negative count marks nothing
    CHECK(dueAt(box, 8, t0 + 3 * kSnapshotUs).ids() == std::vector<uint32_t>{4});
}

TEST_CASE("capacity at 150 ms RTT: 8 events per tick for 30 s with 2% loss each way")
{
    const LinkRun run = runLossyLink(1, 30);
    INFO("high water " << run.highWater << ", resends " << run.resent << ", slowest ack " << run.maxAckLatencyUs
                       << " us, slowest delivery " << run.maxClientLatencyUs << " us");
    CHECK(run.pushed == 8u * 60u * 30u);

    // The gates (finding 1, B2).
    CHECK(run.highWater <= static_cast<size_t>(kOutboxHighWaterGate));
    CHECK(run.overflow == 0);
    CHECK(run.maxClientLatencyUs <= 1'500'000);
    CHECK(run.maxAckLatencyUs <= 1'500'000);

    // The run is a fair model of the steady state: about 88 events wait for their ack, and losses did cause resends.
    CHECK(run.highWater >= 80);
    CHECK(run.resent > 0);
    // Every event reached the client, every one was acked in the end, and the outbox agreed with the model all along.
    CHECK(run.receivedByClient == run.pushed);
    CHECK(run.acked == run.pushed);
    CHECK(run.finalPending == 0);
    CHECK(run.pendingMatchedModel);
}

TEST_CASE("capacity at 150 ms RTT holds for 30 different loss patterns")
{
    size_t worstHighWater = 0;
    int64_t worstAckUs = 0;
    for (uint64_t seed = 1; seed <= 30; ++seed) {
        const LinkRun run = runLossyLink(seed, 30);
        CAPTURE(seed);
        CHECK(run.highWater <= static_cast<size_t>(kOutboxHighWaterGate));
        CHECK(run.overflow == 0);
        CHECK(run.maxClientLatencyUs <= 1'500'000);
        CHECK(run.maxAckLatencyUs <= 1'500'000);
        CHECK(run.receivedByClient == run.pushed);
        CHECK(run.finalPending == 0);
        CHECK(run.pendingMatchedModel);
        worstHighWater = std::max(worstHighWater, run.highWater);
        worstAckUs = std::max(worstAckUs, run.maxAckLatencyUs);
    }
    MESSAGE("worst high water over 30 seeds: " << worstHighWater << " of " << kOutboxCapacity
                                               << "; slowest ack: " << worstAckUs << " us");
}
} // TEST_SUITE("net/events")
