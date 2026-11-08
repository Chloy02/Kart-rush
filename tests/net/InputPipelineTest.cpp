// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The tick-tagged input pipeline (Task 7): the client's InputSender and the server's SeatInputBuffer: exact
// application, the repeat rule, late edges that merge once, the lead measurement, and what a hostile or broken peer
// can and cannot do. The bit packing and the message formats are in BitPackingTest.cpp.
#include "net/model/InputPipeline.hpp"

#include "core/Rng.hpp"
#include "net/model/Wire.hpp"
#include "sim/SimTypes.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <initializer_list>
#include <limits>
#include <span>
#include <vector>

using namespace kr::net;
using kr::core::Rng;
using kr::sim::InputCmd;
using kr::sim::kFireHeld;
using kr::sim::kFirePressed;
using kr::sim::kFireReleased;
using kr::sim::Tick;

namespace {

constexpr uint8_t kHeldPressed = kFireHeld | kFirePressed;

InputCmd cmd(int steer, int throttle, uint8_t buttons = 0, uint8_t charge = 0)
{
    return InputCmd{static_cast<int8_t>(steer), static_cast<int8_t>(throttle), buttons, charge};
}

// A different, canonical command for every tick, with a press now and then and a release at the end of each hold, so
// that a mix-up of ticks, or a lost edge, shows.
InputCmd cmdFor(Tick t)
{
    const int steer = static_cast<int>(t % 200) - 100;
    const int throttle = 127 - static_cast<int>(t % 50);
    switch (t % 4) {
    case 0:
        return cmd(steer, throttle, kHeldPressed);
    case 1:
        return cmd(steer, throttle, kFireHeld);
    case 2:
        return cmd(steer, throttle, kFireReleased, static_cast<uint8_t>(t % 250));
    default:
        return cmd(steer, throttle);
    }
}

InputRun runOf(Tick firstTick, std::initializer_list<InputCmd> cmds)
{
    InputRun run;
    run.firstTick = firstTick;
    for (const InputCmd& c : cmds) {
        run.cmds[static_cast<size_t>(run.count++)] = c;
    }
    return run;
}

// The commands of ticks first to last, as cmdFor makes them. At most 12 ticks.
InputRun runFor(Tick first, Tick last)
{
    InputRun run;
    run.firstTick = first;
    for (Tick t = first; t <= last && run.count < kMaxInputsPerPacket; ++t) {
        run.cmds[static_cast<size_t>(run.count++)] = cmdFor(t);
        if (t == last) {
            break; // last may be the largest tick: ++t would wrap to 0 and loop on
        }
    }
    return run;
}

// Equal in the commands that count: a run's first tick means nothing without commands.
bool sameRun(const InputRun& a, const InputRun& b)
{
    if (a.count != b.count || (a.count > 0 && a.firstTick != b.firstTick)) {
        return false;
    }
    return std::equal(a.cmds.begin(), a.cmds.begin() + a.count, b.cmds.begin());
}

} // namespace

TEST_SUITE("net/inputs") {
// ---- InputSender ----

TEST_CASE("InputSender: unacked() is the newest 12, oldest first, and an ack stops the resend")
{
    InputSender s;
    CHECK(s.unacked().count == 0);
    for (Tick t = 0; t < 20; ++t) {
        s.record(t, cmdFor(t));
    }
    CHECK(s.newestRecorded() == 19);
    CHECK(sameRun(s.unacked(), runFor(8, 19)));

    s.ackThrough(15);
    CHECK(sameRun(s.unacked(), runFor(16, 19)));
    s.ackThrough(10); // an older ack arriving late changes nothing
    CHECK(sameRun(s.unacked(), runFor(16, 19)));
    s.ackThrough(19);
    CHECK(s.unacked().count == 0);

    s.record(20, cmdFor(20));
    CHECK(sameRun(s.unacked(), runFor(20, 20)));
}

TEST_CASE("InputSender: an ack past the newest recorded input cannot silence the client")
{
    InputSender s;
    s.ackThrough(50); // before anything is recorded: nothing to acknowledge
    for (Tick t = 100; t < 105; ++t) {
        s.record(t, cmdFor(t));
    }
    s.ackThrough(1'000'000); // hostile or broken: clamped to the newest
    CHECK(s.unacked().count == 0);
    s.record(105, cmdFor(105));
    CHECK(sameRun(s.unacked(), runFor(105, 105)));
}

TEST_CASE("InputSender: at() covers the last 64 ticks")
{
    InputSender s;
    for (Tick t = 0; t < 100; ++t) {
        s.record(t, cmdFor(t));
    }
    CHECK_FALSE(s.at(35).has_value());
    for (Tick t = 36; t < 100; ++t) {
        REQUIRE(s.at(t).has_value());
        CHECK(*s.at(t) == canonicalInput(cmdFor(t)));
    }
    CHECK_FALSE(s.at(100).has_value()); // not recorded yet

    // Ticks that skip forward, as after a resync, leave a hole that at() reports and unacked() stops at.
    InputSender gap;
    for (Tick t = 0; t < 10; ++t) {
        gap.record(t, cmdFor(t));
    }
    for (Tick t = 20; t < 23; ++t) {
        gap.record(t, cmdFor(t));
    }
    CHECK_FALSE(gap.at(15).has_value());
    CHECK(gap.at(5).has_value());
    CHECK(sameRun(gap.unacked(), runFor(20, 22)));
    gap.record(200, cmdFor(200)); // a jump beyond the history forgets the old ticks
    CHECK_FALSE(gap.at(22).has_value());
    CHECK(gap.at(200).has_value());
}

TEST_CASE("InputSender: a recorded tick keeps its first value, and a tick older than the history is ignored")
{
    InputSender s;
    s.record(50, cmd(1, 2));
    s.record(50, cmd(9, 9)); // would change what the server may already have echoed
    CHECK(*s.at(50) == cmd(1, 2));
    s.record(200, cmd(3, 3));
    s.record(100, cmd(4, 4)); // 100 behind the newest: not kept
    CHECK_FALSE(s.at(100).has_value());
    CHECK(s.newestRecorded() == 200);
    s.record(180, cmd(5, 5)); // a skipped tick still inside the history may be filled
    CHECK(*s.at(180) == cmd(5, 5));
}

TEST_CASE("inputs are canonical: the sender, the wire and the server buffer agree on every input (m21)")
{
    const InputCmd raw = cmd(-128, -128, 0x20 | kFireReleased | kFireHeld, 9);
    const InputCmd rawNoRelease = cmd(0, 127, 0x28 | kFirePressed, 77);
    InputSender sender;
    sender.record(10, raw);
    sender.record(11, rawNoRelease);
    CHECK(*sender.at(10) == cmd(-127, -127, kFireReleased | kFireHeld, 9));
    CHECK(*sender.at(11) == cmd(0, 127, kFirePressed, 0));

    InputUpMsg up;
    up.inputs = sender.unacked();
    InputUpMsg decoded;
    std::array<uint8_t, 64> wire{};
    const size_t n = encode(up, wire);
    REQUIRE(n > 0);
    REQUIRE(decode(std::span<const uint8_t>(wire.data(), n), decoded));
    SeatInputBuffer server;
    server.receive(decoded.inputs, 10);
    // The server's echo of an input is the client's own history entry, byte for byte.
    CHECK(server.take(10).cmd == *sender.at(10));
    CHECK(server.take(11).cmd == *sender.at(11));

    // And a buffer fed the raw command directly canonicalises it as well.
    SeatInputBuffer direct;
    direct.receive(runOf(10, {raw, rawNoRelease}), 10);
    CHECK(direct.take(10).cmd == *sender.at(10));
    CHECK(direct.take(11).cmd == *sender.at(11));
}

// ---- SeatInputBuffer: applying inputs ----

TEST_CASE("SeatInputBuffer: inputs for ticks 10 to 20 delivered in shuffled runs are applied exactly")
{
    // Eleven inputs in runs of 1 to 4, delivered in a shuffled order, all before tick 10 is applied.
    std::vector<InputRun> runs;
    Rng rng(0x5EA7, 3);
    for (Tick t = 10; t <= 20;) {
        const Tick last = std::min<Tick>(20, t + rng.nextBelow(4));
        runs.push_back(runFor(t, last));
        t = last + 1;
    }
    for (size_t i = runs.size(); i > 1; --i) { // Fisher-Yates with the fixed generator
        std::swap(runs[i - 1], runs[rng.nextBelow(static_cast<uint32_t>(i))]);
    }
    SeatInputBuffer buffer;
    for (const InputRun& run : runs) {
        buffer.receive(run, 10);
    }
    for (Tick t = 10; t <= 20; ++t) {
        const AppliedInput applied = buffer.take(t);
        CHECK(applied.cmd == canonicalInput(cmdFor(t)));
        CHECK_FALSE(applied.repeated);
    }
    CHECK(buffer.droppedInputs() == 0);
    CHECK(buffer.newestReceived() == 20);
}

TEST_CASE("SeatInputBuffer: a missing tick repeats the levels of the previous one, and only the levels")
{
    SeatInputBuffer buffer;
    buffer.receive(runOf(5, {cmd(50, 127, kHeldPressed)}), 5);
    const AppliedInput first = buffer.take(5);
    CHECK(first.cmd == cmd(50, 127, kHeldPressed));
    CHECK_FALSE(first.repeated);
    for (Tick t = 6; t <= 8; ++t) {
        const AppliedInput repeat = buffer.take(t);
        CHECK(repeat.cmd == cmd(50, 127, kFireHeld));
        CHECK(repeat.repeated);
    }
    // A release is an edge: the tick after it repeats a button that is no longer held.
    buffer.receive(runOf(9, {cmd(0, 0, kFireReleased, 30)}), 9);
    CHECK(buffer.take(9).cmd == cmd(0, 0, kFireReleased, 30));
    CHECK(buffer.take(10).cmd == cmd(0, 0, 0, 0));

    // Before the first input arrives, the repeated input is the idle one.
    SeatInputBuffer idle;
    const AppliedInput nothing = idle.take(0);
    CHECK(nothing.cmd == InputCmd{});
    CHECK(nothing.repeated);
}

TEST_CASE("SeatInputBuffer: a duplicate input is idempotent and keeps the first value")
{
    SeatInputBuffer buffer;
    buffer.receive(runFor(30, 33), 30);
    buffer.receive(runFor(30, 33), 30);
    buffer.receive(runOf(31, {cmd(5, 5)}), 30); // a different value for a stored tick: the first one stays
    for (Tick t = 30; t <= 33; ++t) {
        const AppliedInput applied = buffer.take(t);
        CHECK(applied.cmd == canonicalInput(cmdFor(t)));
        CHECK_FALSE(applied.repeated);
    }
    CHECK(buffer.droppedInputs() == 0);
}

// ---- SeatInputBuffer: late inputs ----

TEST_CASE("SeatInputBuffer: a late press merges into the next tick, and a late release keeps its charge")
{
    SeatInputBuffer press;
    press.receive(runOf(14, {cmd(0, 100, kFireHeld)}), 14);
    CHECK(press.take(14).cmd == cmd(0, 100, kFireHeld));
    CHECK(press.take(15).repeated); // tick 15 has not arrived
    press.receive(runOf(15, {cmd(0, 100, kHeldPressed)}), 16);
    const AppliedInput at16 = press.take(16);
    CHECK((at16.cmd.buttons & kFirePressed) != 0);
    CHECK(at16.repeated); // nothing was tagged for 16: the late edge does not make it exact
    CHECK(at16.cmd == cmd(0, 100, kHeldPressed));
    CHECK(press.take(17).cmd == cmd(0, 100, kFireHeld)); // and the press is gone again

    SeatInputBuffer release;
    release.receive(runOf(14, {cmd(0, 100, kFireHeld)}), 14);
    (void)release.take(14);
    (void)release.take(15);
    release.receive(runOf(15, {cmd(0, 100, kFireReleased, 37)}), 16);
    const AppliedInput r16 = release.take(16);
    CHECK((r16.cmd.buttons & kFireReleased) != 0);
    CHECK(r16.cmd.charge == 37);
    CHECK(release.take(17).cmd.charge == 0);
}

TEST_CASE("SeatInputBuffer: late edges are OR-ed into an exact input, and a release keeps the larger charge")
{
    for (const uint8_t exactCharge : {uint8_t{0}, uint8_t{20}, uint8_t{90}}) {
        SeatInputBuffer buffer;
        (void)buffer.take(14);
        (void)buffer.take(15);
        buffer.receive(runOf(15, {cmd(0, 0, kFireReleased, 50)}), 16); // late
        const InputCmd exact = exactCharge == 0 ? cmd(10, 20, kFireHeld) : cmd(10, 20, kFireReleased, exactCharge);
        buffer.receive(runOf(16, {exact}), 16);
        const AppliedInput applied = buffer.take(16);
        CHECK_FALSE(applied.repeated);
        CHECK((applied.cmd.buttons & kFireReleased) != 0);
        CHECK(applied.cmd.charge == std::max<uint8_t>(50, exactCharge));
        CHECK(applied.cmd.steer == 10);
        CHECK(applied.cmd.throttle == 20);
    }
}

TEST_CASE("SeatInputBuffer: late releases that merge into one tick keep the largest charge, in either order")
{
    for (const bool largerFirst : {true, false}) {
        SeatInputBuffer buffer;
        for (Tick t = 14; t <= 16; ++t) {
            (void)buffer.take(t);
        }
        const InputCmd big = cmd(0, 0, kFireReleased, 50);
        const InputCmd small = cmd(0, 0, kFireReleased, 20);
        buffer.receive(largerFirst ? runOf(14, {big, small}) : runOf(14, {small, big}), 17);
        const AppliedInput applied = buffer.take(17);
        CHECK((applied.cmd.buttons & kFireReleased) != 0);
        CHECK(applied.cmd.charge == 50);
    }
}

TEST_CASE("SeatInputBuffer: a late edge merges once, however many redundant copies arrive")
{
    SeatInputBuffer buffer;
    (void)buffer.take(14);
    (void)buffer.take(15);
    const InputRun late = runOf(15, {cmd(0, 100, kHeldPressed)});
    buffer.receive(late, 16);
    CHECK((buffer.take(16).cmd.buttons & kFirePressed) != 0);
    buffer.receive(late, 17);
    CHECK((buffer.take(17).cmd.buttons & kFirePressed) == 0);
    buffer.receive(late, 18);
    CHECK((buffer.take(18).cmd.buttons & kFirePressed) == 0);
    // And in a longer run, with neighbours that have no edges of their own.
    buffer.receive(runOf(14, {cmd(0, 100, kFireHeld), late.cmds[0], cmd(0, 100, kFireHeld)}), 19);
    CHECK((buffer.take(19).cmd.buttons & (kFirePressed | kFireReleased)) == 0);
    CHECK(buffer.droppedInputs() == 0);
}

TEST_CASE("SeatInputBuffer: an input that arrived on time never merges again as a redundant copy")
{
    // The usual case: a run carries the last 12 inputs, so every packet repeats ticks that were applied already.
    SeatInputBuffer buffer;
    buffer.receive(runOf(20, {cmd(0, 50, kHeldPressed)}), 20);
    CHECK((buffer.take(20).cmd.buttons & kFirePressed) != 0);
    buffer.receive(runOf(20, {cmd(0, 50, kHeldPressed), cmd(0, 50, kFireHeld)}), 21);
    const AppliedInput at21 = buffer.take(21);
    CHECK((at21.cmd.buttons & kFirePressed) == 0);
    CHECK_FALSE(at21.repeated);
}

TEST_CASE("SeatInputBuffer: the duplicate record survives inputs 63 ticks ahead of it")
{
    // An input far ahead shares a slot with a 64-tick-old one in a ring of 64; the record must keep both apart.
    SeatInputBuffer buffer;
    buffer.receive(runOf(100, {cmd(0, 50, kHeldPressed)}), 100);
    (void)buffer.take(100);
    buffer.receive(runOf(164, {cmd(1, 1)}), 101); // 63 ahead: kept, and it lands in the slot of 100 mod 64
    buffer.receive(runOf(100, {cmd(0, 50, kHeldPressed)}), 101); // a redundant copy of the applied press
    const AppliedInput at101 = buffer.take(101);
    CHECK((at101.cmd.buttons & kFirePressed) == 0);
    CHECK(buffer.droppedInputs() == 0);
}

// ---- SeatInputBuffer: hostile or broken input ----

TEST_CASE("SeatInputBuffer: inputs too far ahead or too old are dropped and counted, never applied (Minor 4)")
{
    SeatInputBuffer buffer;
    const Tick next = 300;
    buffer.receive(runOf(next + 64, {cmd(1, 1)}), next); // exactly 64 ahead: dropped
    CHECK(buffer.droppedInputs() == 1);
    buffer.receive(runOf(next + 63, {cmd(2, 2)}), next); // 63 ahead: kept
    CHECK(buffer.droppedInputs() == 1);
    buffer.receive(runOf(next - 65, {cmd(0, 0, kHeldPressed)}), next); // 65 old: dropped
    CHECK(buffer.droppedInputs() == 2);
    buffer.receive(runOf(next - 64, {cmd(0, 0, kFirePressed)}), next); // 64 old: still merged
    CHECK(buffer.droppedInputs() == 2);
    // A press from 3 s ago does not fire now, and redelivering it changes nothing.
    buffer.receive(runOf(next - 180, {cmd(0, 0, kHeldPressed), cmd(0, 0, kHeldPressed)}), next);
    buffer.receive(runOf(next - 180, {cmd(0, 0, kHeldPressed), cmd(0, 0, kHeldPressed)}), next);
    CHECK(buffer.droppedInputs() == 6);
    const AppliedInput applied = buffer.take(next);
    CHECK(applied.cmd.buttons == kFirePressed); // only the 64-old one, once
    CHECK(buffer.take(next + 1).cmd.buttons == 0);
}

TEST_CASE("SeatInputBuffer: a late input is not merged a second time once the ring has moved past it")
{
    // Tick 15 merges at next = 16; 64 ticks later a copy of it is too old to be told from a new input.
    SeatInputBuffer buffer;
    (void)buffer.take(15);
    buffer.receive(runOf(15, {cmd(0, 0, kHeldPressed)}), 16);
    CHECK((buffer.take(16).cmd.buttons & kFirePressed) != 0);
    for (Tick t = 17; t < 80; ++t) {
        (void)buffer.take(t);
    }
    buffer.receive(runOf(15, {cmd(0, 0, kHeldPressed)}), 80);
    CHECK((buffer.take(80).cmd.buttons & kFirePressed) == 0);
    CHECK(buffer.droppedInputs() == 1);
}

TEST_CASE("SeatInputBuffer: a run at the edge of the tick counter neither wraps nor crashes")
{
    SeatInputBuffer buffer;
    const Tick top = std::numeric_limits<Tick>::max();
    buffer.receive(runFor(top - 3, top - 3), 10);                                     // far ahead
    buffer.receive(runOf(top - 1, {cmd(1, 1), cmd(2, 2), cmd(3, 3), cmd(4, 4)}), 10); // would wrap past the top
    buffer.receive(runOf(0, {cmd(1, 1)}), top);
    CHECK(buffer.droppedInputs() == 6);
    CHECK(buffer.take(10).repeated);
    InputRun oversized = runFor(10, 21);
    oversized.count = 99; // a count out of range is cut, not indexed
    buffer.receive(oversized, 10);
    InputRun empty;
    empty.count = 0;
    buffer.receive(empty, 10);
    InputRun negative;
    negative.count = -3;
    buffer.receive(negative, 10);
}

TEST_CASE("SeatInputBuffer: one seat's garbage does not change another seat's buffer")
{
    SeatInputBuffer honest;
    SeatInputBuffer hostile;
    SeatInputBuffer alone;
    Rng rng(0xBADC0DE, 9);
    for (Tick t = 0; t < 200; ++t) {
        const InputRun real = runFor(t, t + 2);
        honest.receive(real, t);
        alone.receive(real, t);
        InputRun junk;
        junk.firstTick = rng.nextU32();
        junk.count = static_cast<int>(rng.nextBelow(13));
        for (auto& c : junk.cmds) {
            c = cmd(static_cast<int>(rng.nextBelow(256)) - 128, static_cast<int>(rng.nextBelow(256)) - 128,
                    static_cast<uint8_t>(rng.nextBelow(256)), static_cast<uint8_t>(rng.nextBelow(256)));
        }
        hostile.receive(junk, t);
        CHECK(honest.take(t).cmd == alone.take(t).cmd);
        (void)hostile.take(t);
    }
    CHECK(honest.droppedInputs() == 0);
    CHECK(hostile.droppedInputs() > 0);
}

// ---- SeatInputBuffer: the lead ----

TEST_CASE("lead: unknown before any run, and a run's lead is its newest tick minus the next tick")
{
    SeatInputBuffer buffer;
    CHECK(buffer.leadTicks() == kLeadUnknown);
    buffer.receive(runFor(50, 52), 50); // newest 52, next 50
    CHECK(buffer.leadTicks() == 2);
    (void)buffer.take(50);
    CHECK(buffer.leadTicks() == 2);
}

TEST_CASE("lead survives redundancy and loss")
{
    // Each tick a run of the last 12 inputs, sent 2 ticks early; 2% of the runs are lost (a fixed seed).
    SeatInputBuffer buffer;
    Rng rng(0x1EAD, 5);
    int lost = 0;
    for (Tick t = 0; t < 600; ++t) {
        if (rng.nextBelow(100) < 2) {
            ++lost;
        } else {
            const Tick newest = t + 2;
            buffer.receive(runFor(newest >= 11 ? newest - 11 : 0, newest), t);
        }
        (void)buffer.take(t);
        if (t >= 30) {
            // Older inputs in a redundant run give no sample, and a lost run gives none rather than a low one.
            REQUIRE(buffer.leadTicks() == 2);
        }
    }
    CHECK(lost > 0);
}

TEST_CASE("lead: with no run in the last 30 server ticks it is unknown again")
{
    SeatInputBuffer buffer;
    buffer.receive(runFor(100, 102), 100); // lead 2, sampled at server tick 100
    for (Tick t = 100; t <= 129; ++t) {
        (void)buffer.take(t);
        REQUIRE(buffer.leadTicks() == 2); // ticks 100 to 129 are the 30 ticks the sample covers
    }
    (void)buffer.take(130);
    CHECK(buffer.leadTicks() == kLeadUnknown);
    // A later run is a sample again.
    buffer.receive(runFor(135, 135), 133);
    CHECK(buffer.leadTicks() == 2);
}

TEST_CASE("lead: the report is the minimum over the window, and an old low sample leaves it")
{
    SeatInputBuffer buffer;
    buffer.receive(runFor(50, 50), 50); // lead 0
    (void)buffer.take(50);
    for (Tick t = 51; t < 70; ++t) {
        buffer.receive(runFor(t + 3, t + 3), t); // lead 3
        (void)buffer.take(t);
    }
    CHECK(buffer.leadTicks() == 0);
    for (Tick t = 70; t < 85; ++t) {
        buffer.receive(runFor(t + 3, t + 3), t);
        (void)buffer.take(t);
    }
    CHECK(buffer.leadTicks() == 3); // the sample at 50 is more than 30 ticks old
}

TEST_CASE("lead samples saturate: they never wrap and never equal the unknown value")
{
    SeatInputBuffer behind;
    behind.receive(runFor(100, 100), 300); // 200 behind: dropped as too old, still a sample
    CHECK(behind.leadTicks() == -127);
    CHECK(behind.leadTicks() != kLeadUnknown);
    CHECK(behind.droppedInputs() == 1);

    SeatInputBuffer ahead;
    ahead.receive(runFor(500, 500), 100); // 400 ahead
    CHECK(ahead.leadTicks() == 127);

    SeatInputBuffer extremeUp;
    extremeUp.receive(runOf(std::numeric_limits<Tick>::max(), {cmd(1, 1)}), 0);
    CHECK(extremeUp.leadTicks() == 127);
    SeatInputBuffer extremeDown;
    extremeDown.receive(runOf(0, {cmd(1, 1)}), std::numeric_limits<Tick>::max());
    CHECK(extremeDown.leadTicks() == -127);

    // The edges of the range itself.
    SeatInputBuffer edge;
    edge.receive(runFor(127, 127), 0);
    CHECK(edge.leadTicks() == 127);
    SeatInputBuffer edgeLow;
    edgeLow.receive(runFor(0, 0), 127);
    CHECK(edgeLow.leadTicks() == -127);
}

TEST_CASE("lead: a duplicate or a reordered copy of an earlier run gives no sample")
{
    SeatInputBuffer buffer;
    buffer.receive(runFor(50, 52), 50); // newest 52, next 50: lead 2
    (void)buffer.take(50);
    buffer.receive(runFor(51, 53), 51); // lead 2
    (void)buffer.take(51);
    // The same packet delivered again 3 ticks later would measure 53 - 54 = -1: a copy is not a new tick's lead.
    buffer.receive(runFor(51, 53), 54);
    CHECK(buffer.leadTicks() == 2);
    // And an older run that arrives after a newer one: 52 - 55 = -3.
    buffer.receive(runFor(49, 52), 55);
    CHECK(buffer.leadTicks() == 2);
}

TEST_CASE("lead: a run with a far-ahead tick does not stop later runs from being sampled")
{
    SeatInputBuffer buffer;
    buffer.receive(runOf(1'000'000, {cmd(1, 1)}), 100); // a hostile or broken tick, sampled as +127
    (void)buffer.take(100);
    buffer.receive(runFor(103, 103), 101);
    (void)buffer.take(101);
    CHECK(buffer.leadTicks() == 2); // the later, honest sample is in: the minimum
}

// ---- SeatInputBuffer: what the server tells the client ----

TEST_CASE("SeatInputBuffer: newestReceived counts stored and late inputs, never a dropped one")
{
    SeatInputBuffer buffer;
    CHECK(buffer.newestReceived() == 0);
    buffer.receive(runFor(20, 22), 20);
    CHECK(buffer.newestReceived() == 22);
    buffer.receive(runFor(18, 19), 21); // late: merged, but not newer
    CHECK(buffer.newestReceived() == 22);
    buffer.receive(runOf(5000, {cmd(1, 1)}), 21); // dropped
    CHECK(buffer.newestReceived() == 22);

    SeatInputBuffer lateOnly; // every input late: the client's clock is behind, but the server holds what it sent
    (void)lateOnly.take(50);
    lateOnly.receive(runFor(48, 49), 51);
    CHECK(lateOnly.newestReceived() == 49);
}

TEST_CASE("SeatInputBuffer: heldAfter is the contiguous stored run after a tick, at most 12")
{
    SeatInputBuffer buffer;
    buffer.receive(runFor(21, 23), 20);
    buffer.receive(runFor(25, 25), 20); // 24 is missing
    CHECK(sameRun(buffer.heldAfter(20), runFor(21, 23)));
    CHECK(sameRun(buffer.heldAfter(22), runFor(23, 23)));
    const InputRun none = buffer.heldAfter(23);
    CHECK(none.count == 0);
    CHECK(none.firstTick == 24);
    CHECK(sameRun(buffer.heldAfter(24), runFor(25, 25)));
    CHECK(buffer.heldAfter(40).count == 0);

    SeatInputBuffer many;
    many.receive(runFor(30, 41), 30);
    many.receive(runFor(42, 53), 30);
    const InputRun held = many.heldAfter(29);
    CHECK(held.count == kMaxInputsPerPacket);
    CHECK(sameRun(held, runFor(30, 41)));

    // An input that arrived late was merged, not stored: there is nothing to hold for it.
    SeatInputBuffer late;
    (void)late.take(10);
    late.receive(runFor(10, 10), 11);
    CHECK(late.heldAfter(9).count == 0);
}

TEST_CASE("SeatInputBuffer: takeNewSinceLastRelay gives at most the 4 newest, each once per client")
{
    SeatInputBuffer buffer;
    buffer.receive(runFor(10, 20), 10);
    CHECK(sameRun(buffer.takeNewSinceLastRelay(0), runFor(17, 20)));
    CHECK(buffer.takeNewSinceLastRelay(0).count == 0);               // once
    CHECK(sameRun(buffer.takeNewSinceLastRelay(1), runFor(17, 20))); // each client has its own cursor

    buffer.receive(runFor(21, 22), 12);
    CHECK(sameRun(buffer.takeNewSinceLastRelay(0), runFor(21, 22))); // only the new ones, not 19 and 20 again
    CHECK(sameRun(buffer.takeNewSinceLastRelay(1), runFor(21, 22)));

    buffer.receive(runFor(25, 26), 14); // 23 and 24 are missing: the run is the contiguous end
    CHECK(sameRun(buffer.takeNewSinceLastRelay(0), runFor(25, 26)));
    buffer.receive(runFor(24, 24), 14); // older than the newest, and the relay has moved past it
    CHECK(buffer.takeNewSinceLastRelay(0).count == 0);
    buffer.receive(runFor(27, 27), 15);
    CHECK(sameRun(buffer.takeNewSinceLastRelay(0), runFor(27, 27)));

    // A client that is not a seat gets nothing, and nothing is consumed by asking.
    CHECK(buffer.takeNewSinceLastRelay(kr::sim::kMaxKarts).count == 0);
    CHECK(buffer.takeNewSinceLastRelay(255).count == 0);
    CHECK(sameRun(buffer.takeNewSinceLastRelay(2), runFor(24, 27)));

    SeatInputBuffer fresh;
    CHECK(fresh.takeNewSinceLastRelay(0).count == 0);
}

TEST_CASE("SeatInputBuffer: a relay built from the buffer encodes, decodes and equals what was held")
{
    SeatInputBuffer buffer;
    buffer.receive(runFor(100, 103), 100);
    InputRelayMsg m;
    m.serverTick = 101;
    m.runs[0] = RelayRun{4, buffer.takeNewSinceLastRelay(2)};
    m.runCount = 1;
    std::array<uint8_t, 160> wire{};
    const size_t n = encode(m, wire);
    REQUIRE(n > 0);
    InputRelayMsg back;
    REQUIRE(decode(std::span<const uint8_t>(wire.data(), n), back));
    CHECK(back.serverTick == 101);
    REQUIRE(back.runCount == 1);
    CHECK(back.runs[0].seat == 4);
    CHECK(sameRun(back.runs[0].inputs, runFor(100, 103)));
}

// ---- The whole pipeline ----

TEST_CASE("the pipeline applies every input exactly over a lossy link, with acks and 12-input redundancy")
{
    // The client is 2 ticks ahead of the server, sends one InputUp per tick, and 2% are lost; the server's acks
    // reach it 6 ticks later. Every input is applied exactly, none repeated, none merged late.
    InputSender client;
    SeatInputBuffer server;
    Rng rng(0xFEED, 7);
    constexpr Tick kTicks = 400;
    int lostPackets = 0;
    std::array<Tick, kTicks + 16> ackSentAt{};
    for (Tick t = 0; t < kTicks; ++t) {
        // At server time t the client records tick t + 2 and sends everything the server has not acknowledged.
        client.record(t + 2, cmdFor(t + 2));
        InputUpMsg up;
        up.inputs = client.unacked();
        up.timeMs = static_cast<uint16_t>(t);
        std::array<uint8_t, 64> wire{};
        const size_t n = encode(up, wire);
        REQUIRE(n > 0);
        REQUIRE(n <= kInputUpBudgetBytes);
        if (rng.nextBelow(100) < 2) {
            ++lostPackets;
        } else {
            InputUpMsg got;
            REQUIRE(decode(std::span<const uint8_t>(wire.data(), n), got));
            server.receive(got.inputs, t);
        }
        const AppliedInput applied = server.take(t);
        if (t >= 2) {
            REQUIRE(applied.cmd == canonicalInput(cmdFor(t)));
            REQUIRE_FALSE(applied.repeated);
        }
        ackSentAt[t] = server.newestReceived();
        if (t >= 6) {
            client.ackThrough(ackSentAt[t - 6]);
        }
    }
    CHECK(lostPackets > 0);
    CHECK(server.droppedInputs() == 0);
    CHECK(server.leadTicks() == 2);
}
} // TEST_SUITE("net/inputs")
