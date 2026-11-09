// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The input wire formats (Task 7): the InputUp and the InputRelay, each with its byte layout pinned, its size budget,
// the messages the encoder refuses to write, and the malformed packets the decoder rejects. The bit packing and the
// command coding they are built on are in BitPackingTest.cpp, and the input buffers in InputPipelineTest.cpp.
#include "net/model/BitPacking.hpp"
#include "net/model/InputPipeline.hpp"
#include "net/model/Wire.hpp"
#include "sim/SimTypes.hpp"
#include "support/InputTestSupport.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <initializer_list>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

using namespace kr::net;
using kr::sim::InputCmd;
using kr::sim::kFireHeld;
using kr::sim::kFireReleased;
using kr::sim::Tick;
using kr::test::bytesOf;
using kr::test::cmd;
using kr::test::runFor;
using kr::test::runOf;
using kr::test::sameRun;

namespace {

bool sameRelay(const InputRelayMsg& a, const InputRelayMsg& b)
{
    if (a.serverTick != b.serverTick || a.runCount != b.runCount) {
        return false;
    }
    for (int i = 0; i < a.runCount; ++i) {
        const auto k = static_cast<size_t>(i);
        if (a.runs[k].seat != b.runs[k].seat || !sameRun(a.runs[k].inputs, b.runs[k].inputs)) {
            return false;
        }
    }
    return true;
}

// A relay message with one run for each (seat, run) pair, in the order given.
InputRelayMsg relayOf(Tick serverTick, std::initializer_list<std::pair<uint8_t, InputRun>> runs)
{
    InputRelayMsg m;
    m.serverTick = serverTick;
    for (const auto& [seat, run] : runs) {
        m.runs[static_cast<size_t>(m.runCount)] = RelayRun{seat, run};
        ++m.runCount;
    }
    return m;
}

// The bytes encode writes for a message: its output cut to the size it reports; empty when it wrote nothing.
template <typename Message> std::vector<uint8_t> encodedBytes(const Message& m)
{
    std::array<uint8_t, 256> buffer{};
    const size_t n = encode(m, buffer);
    return std::vector<uint8_t>(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(n));
}

// An InputUp packet with the given header fields and `bodyCmds` commands, valid in every other respect: for the
// malformed packets that the encoder will never write.
std::vector<uint8_t> craftUp(uint32_t newestTick, uint32_t countField, uint32_t ackAge, int bodyCmds)
{
    std::array<uint8_t, 128> buffer{};
    BitWriter w(buffer);
    w.writeBits(static_cast<uint32_t>(MessageType::InputUp), 8);
    w.writeBits(newestTick, 32);
    w.writeBits(countField, 4);
    w.writeBits(ackAge, 8);
    w.writeBits(0x1234, 16);
    std::vector<InputCmd> body;
    for (int i = 0; i < bodyCmds; ++i) {
        body.push_back(cmd(i, -i, kFireHeld));
    }
    writeCmdSeq(w, body);
    return std::vector<uint8_t>(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(w.bytesUsed()));
}

InputUpMsg upMsg(Tick first, int count, std::optional<Tick> acked = std::nullopt, uint16_t timeMs = 0)
{
    InputUpMsg m;
    m.inputs = runFor(first, first + static_cast<Tick>(count) - 1);
    m.ackedSnapshot = acked;
    m.timeMs = timeMs;
    return m;
}

bool sameUp(const InputUpMsg& a, const InputUpMsg& b)
{
    return sameRun(a.inputs, b.inputs) && a.ackedSnapshot == b.ackedSnapshot && a.timeMs == b.timeMs;
}

// Every single-bit flip of a good packet either fails to decode, or decodes to a message that is valid: the encoder
// takes it, and what it writes decodes to the same message.
template <typename Message, typename Same> void checkEveryBitFlip(const std::vector<uint8_t>& bytes, Same same)
{
    for (size_t bit = 0; bit < bytes.size() * 8; ++bit) {
        std::vector<uint8_t> flipped = bytes;
        flipped[bit / 8] = static_cast<uint8_t>(flipped[bit / 8] ^ (1u << (bit % 8)));
        Message m;
        if (decode(flipped, m)) {
            const std::vector<uint8_t> again = encodedBytes(m);
            REQUIRE_FALSE(again.empty());
            Message twice;
            REQUIRE(decode(again, twice));
            CHECK(same(twice, m));
        }
    }
}

} // namespace

TEST_SUITE("net/inputs") {
// ---- InputUp ----

TEST_CASE("InputUp: the byte layout is pinned")
{
    // Two commands, A = {50, 127, held} then B = {-20, 5}; newest tick 101, ack 96 (age 5), timeMs 0x1234.
    InputUpMsg m;
    m.inputs = runOf(100, {cmd(50, 127, kFireHeld), cmd(-20, 5)});
    m.ackedSnapshot = 96;
    m.timeMs = 0x1234;
    CHECK(encodedBytes(m) ==
          bytesOf({0x04, 0x65, 0x00, 0x00, 0x00, 0x52, 0x40, 0x23, 0x21, 0xF3, 0x17, 0xEC, 0x05, 0x00}));

    // The same with B = A: the second command is one bit.
    m.inputs = runOf(100, {cmd(50, 127, kFireHeld), cmd(50, 127, kFireHeld)});
    CHECK(encodedBytes(m) == bytesOf({0x04, 0x65, 0x00, 0x00, 0x00, 0x52, 0x40, 0x23, 0x21, 0xF3, 0x97}));

    // No ack is 255; one command with a release carries its charge. timeMs wraps at 65,536.
    InputUpMsg lone;
    lone.inputs = runOf(1000, {cmd(7, -8, kFireReleased, 200)});
    lone.timeMs = 0xFFFF;
    CHECK(encodedBytes(lone) == bytesOf({0x04, 0xE8, 0x03, 0x00, 0x00, 0xF1, 0xFF, 0xFF, 0x7F, 0x80, 0x4F, 0x64}));
}

TEST_CASE("InputUp: an input that repeats the previous one costs one bit, and the worst case fits the budget")
{
    // Twelve identical inputs: 68 header bits + 19 + 11 = 98 bits = 13 B (ADR-004).
    InputUpMsg same;
    same.inputs.firstTick = 500;
    same.inputs.count = kMaxInputsPerPacket;
    same.inputs.cmds.fill(cmd(50, 127, kFireHeld));
    same.ackedSnapshot = 498;
    CHECK(encodedBytes(same).size() == 13);

    // Twelve distinct inputs, every one with a release: 68 + 27 + 11 * 28 = 403 bits = 51 B, inside the 55 B budget.
    InputUpMsg worst;
    worst.inputs.firstTick = 500;
    worst.inputs.count = kMaxInputsPerPacket;
    for (int i = 0; i < kMaxInputsPerPacket; ++i) {
        worst.inputs.cmds[static_cast<size_t>(i)] = cmd(i - 6, 10 * i, kFireReleased, static_cast<uint8_t>(i + 1));
    }
    const std::vector<uint8_t> bytes = encodedBytes(worst);
    CHECK(bytes.size() == 51);
    CHECK(bytes.size() == kMaxInputUpBytes);
    CHECK(bytes.size() <= kInputUpBudgetBytes);

    InputUpMsg back;
    REQUIRE(decode(bytes, back));
    CHECK(sameUp(back, worst));
}

TEST_CASE("InputUp: every count from 1 to 12 round-trips, with and without an ack")
{
    for (int count = 1; count <= kMaxInputsPerPacket; ++count) {
        for (const bool acked : {false, true}) {
            const InputUpMsg m = upMsg(1000, count, acked ? std::optional<Tick>(990) : std::nullopt, 0xBEEF);
            InputUpMsg back;
            REQUIRE(decode(encodedBytes(m), back));
            CHECK(sameUp(back, m));
        }
    }
}

TEST_CASE("InputUp: the ack is an age, and 255 means none")
{
    const Tick newest = 1011;
    const auto roundTrip = [&](std::optional<Tick> acked) {
        InputUpMsg m = upMsg(1000, 12, acked);
        InputUpMsg back;
        REQUIRE(decode(encodedBytes(m), back));
        return back.ackedSnapshot;
    };
    CHECK(roundTrip(newest) == std::optional<Tick>(newest));             // age 0
    CHECK(roundTrip(newest - 254) == std::optional<Tick>(newest - 254)); // the oldest age that is kept
    CHECK_FALSE(roundTrip(newest - 255).has_value());                    // age 255 and older is none
    CHECK_FALSE(roundTrip(0).has_value());
    // An ack later than the newest input has no age; it is sent as none, not as a wrapped age.
    CHECK_FALSE(roundTrip(newest + 1).has_value());
    CHECK_FALSE(roundTrip(std::nullopt).has_value());
}

TEST_CASE("InputUp: a message that cannot be represented is not written")
{
    std::array<uint8_t, 64> buffer;
    buffer.fill(0xAA);
    const auto expectNothing = [&](const InputUpMsg& m) {
        buffer.fill(0xAA);
        CHECK(encode(m, buffer) == 0);
        for (const uint8_t b : buffer) {
            REQUIRE(b == 0xAA);
        }
    };
    InputUpMsg m = upMsg(100, 3);
    m.inputs.count = 0;
    expectNothing(m);
    m.inputs.count = kMaxInputsPerPacket + 1;
    expectNothing(m);
    m.inputs.count = -1;
    expectNothing(m);
    m = upMsg(100, 3);
    m.inputs.firstTick = std::numeric_limits<Tick>::max() - 1; // the third tick would wrap to 0
    expectNothing(m);

    // Too small an output is the same: 0, and not a single byte changed (Wire.hpp's rule).
    const InputUpMsg ok = upMsg(100, 12);
    std::array<uint8_t, 20> small;
    small.fill(0xAA);
    CHECK(encode(ok, small) == 0);
    for (const uint8_t b : small) {
        REQUIRE(b == 0xAA);
    }
}

TEST_CASE("InputUp: malformed packets are rejected and leave the message untouched")
{
    const InputUpMsg good = upMsg(1000, 5, 998, 0x0102);
    const std::vector<uint8_t> bytes = encodedBytes(good);
    REQUIRE(bytes.size() > 10);

    const InputUpMsg sentinel = upMsg(7, 1, std::nullopt, 77);
    const auto rejected = [&](const std::vector<uint8_t>& packet) {
        InputUpMsg m = sentinel;
        const bool ok = decode(packet, m);
        return !ok && sameUp(m, sentinel);
    };

    CHECK(rejected({}));
    // Truncated at every length, and one byte too long.
    for (size_t n = 0; n < bytes.size(); ++n) {
        CHECK(rejected(std::vector<uint8_t>(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(n))));
    }
    std::vector<uint8_t> longer = bytes;
    longer.push_back(0);
    CHECK(rejected(longer));

    std::vector<uint8_t> wrongType = bytes;
    wrongType[0] = static_cast<uint8_t>(MessageType::InputRelay);
    CHECK(rejected(wrongType));

    // The count field is 4 bits: 0 and 13..15 are out of range, whatever follows. The same packets with a count in
    // range are fine, so only the count is what is wrong.
    for (const uint32_t badCount : {0u, 13u, 14u, 15u}) {
        CHECK(rejected(craftUp(100, badCount, 255, static_cast<int>(badCount))));
    }
    InputUpMsg control;
    CHECK(decode(craftUp(100, 3, 5, 3), control));
    CHECK(control.inputs.firstTick == 98);
    CHECK(control.ackedSnapshot == std::optional<Tick>(95));

    // A padding bit that is set: the original is 175 bits in 22 bytes, so bit 7 of the last byte is padding.
    std::vector<uint8_t> padded = bytes;
    padded.back() = static_cast<uint8_t>(padded.back() | 0x80);
    CHECK(rejected(padded));
    InputUpMsg ignoredBack;
    CHECK(decode(bytes, ignoredBack)); // while the original is fine

    // Ticks that would wrap below 0: 12 inputs ending at tick 5 would start at tick -6, and a 5-tick-old ack
    // behind tick 3 would name tick -2.
    CHECK(rejected(craftUp(5, 12, 255, 12)));
    CHECK(decode(craftUp(11, 12, 255, 12), control)); // starting at tick 0 is fine
    CHECK(rejected(craftUp(3, 1, 5, 1)));
    CHECK(decode(craftUp(5, 1, 5, 1), control)); // the ack is tick 0
    CHECK(control.ackedSnapshot == std::optional<Tick>(0));
}

TEST_CASE("InputUp: a single flipped bit never crashes the decoder, and never decodes to what the encoder refuses")
{
    checkEveryBitFlip<InputUpMsg>(encodedBytes(upMsg(2000, 7, 1999, 0x4321)), sameUp);
}

// ---- InputRelay ----

TEST_CASE("InputRelay: an empty relay is 6 B, and decodes back")
{
    const InputRelayMsg empty = relayOf(1001, {});
    CHECK(encodedBytes(empty) == bytesOf({0x07, 0xE9, 0x03, 0x00, 0x00, 0x00}));
    InputRelayMsg back = relayOf(5, {{2, runFor(1, 2)}});
    REQUIRE(decode(encodedBytes(empty), back));
    CHECK(sameRelay(back, empty));
    CHECK(back.runCount == 0);
}

TEST_CASE("InputRelay: the byte layout is pinned")
{
    // S = 1000. Seat 3: two inputs from tick 1002 (+2), the same one twice. Seat 5: one input at 998 (-2), a release.
    const InputRelayMsg m = relayOf(1000, {{3, runOf(1002, {cmd(50, 127, kFireHeld), cmd(50, 127, kFireHeld)})},
                                           {5, runOf(998, {cmd(7, -8, kFireReleased, 200)})}});
    CHECK(encodedBytes(m) ==
          bytesOf({0x07, 0xE8, 0x03, 0x00, 0x00, 0x28, 0x02, 0xC9, 0xFC, 0xA5, 0x3F, 0x07, 0xF8, 0x44, 0x06}));
}

TEST_CASE("InputRelay: runs round-trip, and the worst cases are as sized")
{
    const InputRelayMsg m = relayOf(5000, {{0, runFor(4998, 5001)}, {2, runFor(5003, 5003)}, {7, runFor(4990, 4992)}});
    InputRelayMsg back;
    REQUIRE(decode(encodedBytes(m), back));
    CHECK(sameRelay(back, m));

    // Seven seats of four inputs, each different and with a release: 48 + 7 * (10 + 27 + 3 * 28) = 895 bits = 112 B.
    InputRelayMsg worst;
    worst.serverTick = 5000;
    for (int seat = 0; seat < 7; ++seat) {
        RelayRun& run = worst.runs[static_cast<size_t>(seat)];
        run.seat = static_cast<uint8_t>(seat);
        run.inputs.firstTick = 5001;
        run.inputs.count = kMaxRelayInputsPerSeat;
        for (int i = 0; i < kMaxRelayInputsPerSeat; ++i) {
            run.inputs.cmds[static_cast<size_t>(i)] =
                cmd(i + seat, 5 * i, kFireReleased, static_cast<uint8_t>(1 + i + seat));
        }
        ++worst.runCount;
    }
    CHECK(encodedBytes(worst).size() == 112);
    // All eight seats is the format's largest.
    worst.runs[7] = worst.runs[6];
    worst.runs[7].seat = 7;
    worst.runCount = 8;
    const std::vector<uint8_t> eight = encodedBytes(worst);
    CHECK(eight.size() == kMaxInputRelayBytes);
    InputRelayMsg eightBack;
    REQUIRE(decode(eight, eightBack));
    CHECK(sameRelay(eightBack, worst));
}

TEST_CASE("InputRelay: a message that cannot be represented is not written")
{
    std::array<uint8_t, 160> buffer;
    const auto expectNothing = [&](const InputRelayMsg& m) {
        buffer.fill(0xAA);
        CHECK(encode(m, buffer) == 0);
        for (const uint8_t b : buffer) {
            REQUIRE(b == 0xAA);
        }
    };
    expectNothing(relayOf(100, {{3, runFor(100, 101)}, {3, runFor(102, 103)}})); // a seat twice
    expectNothing(relayOf(100, {{4, runFor(100, 101)}, {3, runFor(102, 103)}})); // out of order
    expectNothing(relayOf(100, {{8, runFor(100, 101)}}));                        // not a seat
    expectNothing(relayOf(100, {{1, InputRun{}}}));                              // no inputs
    expectNothing(relayOf(100, {{1, runFor(100, 104)}}) /* 5 inputs */);
    expectNothing(relayOf(1000, {{1, runFor(871, 872)}}));   // 129 before S: not an s8
    expectNothing(relayOf(1000, {{1, runFor(1128, 1128)}})); // 128 after S

    // The extremes of an s8 are fine.
    for (const Tick first : {Tick{872}, Tick{1127}}) {
        const InputRelayMsg edge = relayOf(1000, {{1, runFor(first, first)}});
        InputRelayMsg back;
        REQUIRE(decode(encodedBytes(edge), back));
        CHECK(sameRelay(back, edge));
    }
    // The ticks must not wrap the counter either: max - 1, max and then 0.
    InputRelayMsg wrap = relayOf(std::numeric_limits<Tick>::max(), {{1, runFor(100, 100)}});
    wrap.runs[0].inputs.firstTick = std::numeric_limits<Tick>::max() - 1;
    wrap.runs[0].inputs.count = 3;
    expectNothing(wrap);
    wrap.runs[0].inputs.count = 2; // max - 1 and max is fine
    CHECK(encodedBytes(wrap).size() > 6);
}

TEST_CASE("InputRelay: malformed packets are rejected and leave the message untouched")
{
    const InputRelayMsg good = relayOf(1000, {{3, runFor(1002, 1003)}, {5, runFor(998, 998)}});
    const std::vector<uint8_t> bytes = encodedBytes(good);
    const InputRelayMsg sentinel = relayOf(9, {{1, runFor(9, 9)}});
    const auto rejected = [&](const std::vector<uint8_t>& packet) {
        InputRelayMsg m = sentinel;
        const bool ok = decode(packet, m);
        return !ok && sameRelay(m, sentinel);
    };

    CHECK(rejected({}));
    for (size_t n = 0; n < bytes.size(); ++n) {
        CHECK(rejected(std::vector<uint8_t>(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(n))));
    }
    std::vector<uint8_t> longer = bytes;
    longer.push_back(0);
    CHECK(rejected(longer));
    std::vector<uint8_t> wrongType = bytes;
    wrongType[0] = static_cast<uint8_t>(MessageType::InputUp);
    CHECK(rejected(wrongType));

    // An empty seat mask with a body: the body can only be trailing bytes.
    std::vector<uint8_t> emptyMaskBody = bytesOf({0x07, 0xE8, 0x03, 0x00, 0x00, 0x00, 0x01, 0x02});
    CHECK(rejected(emptyMaskBody));
    // The mask names a seat whose run is missing.
    CHECK(rejected(bytesOf({0x07, 0xE8, 0x03, 0x00, 0x00, 0x01})));
    // A first tick below 0: S = 5, offset -10.
    CHECK(rejected(bytesOf({0x07, 0x05, 0x00, 0x00, 0x00, 0x01, 0xF6, 0x00, 0x00, 0x00, 0x00})));
    // A set padding bit.
    std::vector<uint8_t> padded = bytes;
    padded.back() = static_cast<uint8_t>(padded.back() | 0x80);
    CHECK(rejected(padded));
}

TEST_CASE("InputRelay: a single flipped bit never crashes the decoder, and never decodes to what the encoder refuses")
{
    const InputRelayMsg good = relayOf(4000, {{1, runFor(3999, 4002)}, {6, runFor(4001, 4002)}});
    checkEveryBitFlip<InputRelayMsg>(encodedBytes(good), sameRelay);
}
} // TEST_SUITE("net/inputs")
