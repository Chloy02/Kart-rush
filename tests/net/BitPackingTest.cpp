// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Bit packing and the input wire formats (Task 7). BitWriter and BitReader: the LSB-first layout pinned by hand-derived
// bytes, an exact round trip over random widths, and the two properties that make them safe to hand untrusted bytes:
// a read past the end returns 0 and fails, and a write that does not fit changes nothing. Then what is built on them:
// the command, the InputUp and the InputRelay, each with its byte layout pinned, its size budget, and its malformed
// packets. The input buffers are in InputPipelineTest.cpp.
#include "net/model/BitPacking.hpp"

#include "core/Rng.hpp"
#include "net/model/InputPipeline.hpp"
#include "net/model/Wire.hpp"
#include "sim/SimTypes.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <initializer_list>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>

using namespace kr::net;
using kr::core::Rng;
using kr::sim::InputCmd;
using kr::sim::kFireHeld;
using kr::sim::kFirePressed;
using kr::sim::kFireReleased;
using kr::sim::Tick;

namespace {

// The largest value `bits` bits hold, as an unsigned number (bits 1..32).
uint32_t maxUnsigned(int bits)
{
    return bits == 32 ? 0xFFFFFFFFu : (1u << bits) - 1u;
}

// A random signed value that fits in `bits` bits, in the whole range including both ends.
int32_t randomSigned(Rng& rng, int bits)
{
    const uint32_t raw = rng.nextU32() & maxUnsigned(bits);
    const uint32_t sign = 1u << (bits - 1);
    return static_cast<int32_t>((raw ^ sign) - sign);
}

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

std::vector<uint8_t> bytesOf(std::initializer_list<int> values)
{
    std::vector<uint8_t> bytes;
    for (const int v : values) {
        bytes.push_back(static_cast<uint8_t>(v));
    }
    return bytes;
}

// One command's bytes as writeInputCmd writes them.
std::vector<uint8_t> commandBytes(InputCmd c)
{
    std::array<uint8_t, 8> buffer{};
    BitWriter w(buffer);
    writeInputCmd(w, c);
    return std::vector<uint8_t>(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(w.bytesUsed()));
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
TEST_CASE("BitWriter: the bit order is LSB-first, pinned by hand-derived bytes")
{
    // 0b101 (3 bits), then 0x1FF (9 bits), then a true bit, then -3 as 4 bits (0b1101). Laid out from bit 0 up:
    // bits 0-2 = 1,0,1; bits 3-11 = nine 1s; bit 12 = 1; bits 13-16 = 1,0,1,1.
    // Byte 0 = bits 0-7 = 1,0,1,1,1,1,1,1 -> 0xFD. Byte 1 = bits 8-15 = 1,1,1,1,1,1,0,1 -> 0xBF. Byte 2 = bit 16.
    std::array<uint8_t, 8> buffer;
    buffer.fill(0xAA); // the writer zero-fills the bytes it reaches, so the caller need not
    BitWriter w(buffer);
    w.writeBits(0b101, 3);
    w.writeBits(0x1FF, 9);
    w.writeBool(true);
    w.writeSigned(-3, 4);
    CHECK_FALSE(w.overflowed());
    CHECK(w.bytesUsed() == 3);
    CHECK(buffer[0] == 0xFD);
    CHECK(buffer[1] == 0xBF);
    CHECK(buffer[2] == 0x01);
    CHECK(buffer[3] == 0xAA); // untouched beyond bytesUsed()

    BitReader r(std::span<const uint8_t>(buffer.data(), w.bytesUsed()));
    CHECK(r.readBits(3) == 0b101);
    CHECK(r.readBits(9) == 0x1FF);
    CHECK(r.readBool());
    CHECK(r.readSigned(4) == -3);
    CHECK(r.bitsRemaining() == 7); // the padding of the last byte
    CHECK_FALSE(r.failed());
}

TEST_CASE("BitWriter: a 32-bit value is little-endian and a wide value spans byte boundaries")
{
    std::array<uint8_t, 8> buffer{};
    BitWriter w(buffer);
    w.writeBits(0xDEADBEEFu, 32);
    CHECK(w.bytesUsed() == 4);
    CHECK(buffer[0] == 0xEF);
    CHECK(buffer[1] == 0xBE);
    CHECK(buffer[2] == 0xAD);
    CHECK(buffer[3] == 0xDE);

    // Offset by 4 bits: the same value now straddles five bytes; the first nibble shares byte 0.
    std::array<uint8_t, 8> shifted{};
    BitWriter w2(shifted);
    w2.writeBits(0xF, 4);
    w2.writeBits(0xDEADBEEFu, 32);
    CHECK(w2.bytesUsed() == 5);
    CHECK(shifted[0] == 0xFF); // the nibble, then the value's low nibble 0xF
    CHECK(shifted[1] == 0xEE);
    CHECK(shifted[2] == 0xDB);
    CHECK(shifted[3] == 0xEA);
    CHECK(shifted[4] == 0x0D); // the value's high nibble 0xD; the padding is 0
}

TEST_CASE("BitWriter: bits above the width are ignored and the padding is zero")
{
    std::array<uint8_t, 4> buffer;
    buffer.fill(0xFF);
    BitWriter w(buffer);
    w.writeBits(0xFFFFFFFFu, 3);
    CHECK(w.bytesUsed() == 1);
    CHECK(buffer[0] == 0x07);
    CHECK(buffer[1] == 0xFF);
}

TEST_CASE("bit packing: 10,000 random values round-trip exactly, unsigned and signed")
{
    Rng rng(0x7B17, 1);
    constexpr int kCount = 10'000;
    struct Item {
        uint32_t unsignedValue;
        int32_t signedValue;
        int bits;
    };
    std::vector<Item> items;
    size_t totalBits = 0;
    for (int i = 0; i < kCount; ++i) {
        const int bits = 1 + static_cast<int>(rng.nextBelow(32));
        items.push_back({rng.nextU32() & maxUnsigned(bits), randomSigned(rng, bits), bits});
        totalBits += 2 * static_cast<size_t>(bits);
    }

    std::vector<uint8_t> buffer((totalBits + 7) / 8, 0xCC);
    BitWriter w(buffer);
    for (const Item& item : items) {
        w.writeBits(item.unsignedValue, item.bits);
        w.writeSigned(item.signedValue, item.bits);
    }
    REQUIRE_FALSE(w.overflowed());
    CHECK(w.bytesUsed() == buffer.size());

    BitReader r(buffer);
    for (const Item& item : items) {
        REQUIRE(r.readBits(item.bits) == item.unsignedValue);
        REQUIRE(r.readSigned(item.bits) == item.signedValue);
    }
    CHECK_FALSE(r.failed());
    CHECK(r.bitsRemaining() < 8);
    // What is left is the padding, and it is zero.
    if (r.bitsRemaining() > 0) {
        CHECK(r.readBits(static_cast<int>(r.bitsRemaining())) == 0);
    }
}

TEST_CASE("BitReader: both ends of every signed width read back")
{
    for (int bits = 1; bits <= 32; ++bits) {
        const int64_t lo = -(int64_t{1} << (bits - 1));
        const int64_t hi = (int64_t{1} << (bits - 1)) - 1;
        std::array<uint8_t, 16> buffer{};
        BitWriter w(buffer);
        w.writeSigned(static_cast<int32_t>(lo), bits);
        w.writeSigned(static_cast<int32_t>(hi), bits);
        w.writeSigned(-1, bits);
        w.writeSigned(0, bits);
        REQUIRE_FALSE(w.overflowed());
        BitReader r(buffer);
        CHECK(r.readSigned(bits) == lo);
        CHECK(r.readSigned(bits) == hi);
        CHECK(r.readSigned(bits) == -1);
        CHECK(r.readSigned(bits) == 0);
    }
}

TEST_CASE("BitReader: reading past the end returns 0 and sets failed(), consuming nothing")
{
    const std::array<uint8_t, 2> bytes{0xFF, 0xFF};
    BitReader r(bytes);
    CHECK(r.readBits(12) == 0xFFF);
    CHECK_FALSE(r.failed());
    CHECK(r.bitsRemaining() == 4);

    CHECK(r.readBits(5) == 0); // one bit too many
    CHECK(r.failed());
    CHECK(r.bitsRemaining() == 4);
    // Failed is permanent: even a read that would fit gives 0, so a decoder checks once at the end.
    CHECK(r.readBits(4) == 0);
    CHECK(r.readSigned(2) == 0);
    CHECK_FALSE(r.readBool());
    CHECK(r.failed());
}

TEST_CASE("BitReader: a read that ends exactly at the end is fine, and an empty buffer fails every read")
{
    const std::array<uint8_t, 1> one{0xA5};
    BitReader exact(one);
    CHECK(exact.readBits(8) == 0xA5);
    CHECK_FALSE(exact.failed());
    CHECK(exact.bitsRemaining() == 0);
    CHECK(exact.readBits(1) == 0);
    CHECK(exact.failed());

    BitReader empty(std::span<const uint8_t>{});
    CHECK(empty.bitsRemaining() == 0);
    CHECK_FALSE(empty.readBool());
    CHECK(empty.failed());
}

TEST_CASE("BitWriter: writing past capacity sets overflowed() and never touches a byte outside the span")
{
    // 16 bytes, of which the writer owns the first 8. The rest is a guard of 0xAA.
    std::vector<uint8_t> memory(16, 0xAA);
    BitWriter w(std::span<uint8_t>(memory.data(), 8));
    for (int i = 0; i < 8; ++i) {
        w.writeBits(0xFFFFFFFFu, 8);
    }
    CHECK_FALSE(w.overflowed()); // exactly full is not an overflow
    CHECK(w.bytesUsed() == 8);

    w.writeBits(1, 1);
    CHECK(w.overflowed());
    w.writeBits(0xFFFFFFFFu, 32);
    w.writeSigned(-1, 32);
    w.writeBool(true);
    CHECK(w.overflowed());
    CHECK(w.bytesUsed() == 8);
    for (size_t i = 8; i < memory.size(); ++i) {
        REQUIRE(memory[i] == 0xAA);
    }
    for (size_t i = 0; i < 8; ++i) {
        CHECK(memory[i] == 0xFF); // and the owned bytes keep what was written before the overflow
    }
}

TEST_CASE("BitWriter: a write that does not fit writes nothing, and the overflow is permanent")
{
    std::vector<uint8_t> memory(8, 0xAA);
    BitWriter w(std::span<uint8_t>(memory.data(), 3)); // 24 bits
    w.writeBits(0xFFFF, 16);
    w.writeBits(0xFFFFFFFFu, 32); // would need 48 bits: not even the 8 that are free are written
    CHECK(w.overflowed());
    CHECK(w.bytesUsed() == 2);
    CHECK(memory[2] == 0xAA);
    w.writeBits(1, 1); // would fit, but the stream is already broken: what is held stays a prefix of the stream
    CHECK(w.bytesUsed() == 2);
    CHECK(memory[2] == 0xAA);
    for (size_t i = 3; i < memory.size(); ++i) {
        REQUIRE(memory[i] == 0xAA);
    }

    BitWriter none{std::span<uint8_t>{}};
    none.writeBool(true);
    CHECK(none.overflowed());
    CHECK(none.bytesUsed() == 0);
}

TEST_CASE("bit packing: a width outside 1..32 fails the stream instead of shifting out of range")
{
    std::array<uint8_t, 8> buffer{};
    for (const int bits : {0, -1, 33, 100}) {
        BitWriter w(buffer);
        w.writeBits(1, bits);
        CHECK(w.overflowed());
        CHECK(w.bytesUsed() == 0);

        BitReader r(buffer);
        CHECK(r.readBits(bits) == 0);
        CHECK(r.failed());
        CHECK(r.bitsRemaining() == 64);
    }
}

// ---- Commands ----

TEST_CASE("command coding: the layout is pinned, with the charge only after a release")
{
    // s8 steer, s8 throttle, u3 buttons: 19 bits. Press and hold: buttons 0b011.
    CHECK(commandBytes(cmd(50, 127, kHeldPressed)) == bytesOf({0x32, 0x7F, 0x03}));
    // A release adds u8 charge: 27 bits. Buttons 0b100 fill bits 16-18; the charge 37 starts at bit 19.
    CHECK(commandBytes(cmd(-1, 0, kFireReleased, 37)) == bytesOf({0xFF, 0x00, 0x2C, 0x01}));

    std::array<uint8_t, 8> buffer{};
    BitWriter w(buffer);
    writeInputCmd(w, cmd(-1, 0, kFireReleased, 37));
    BitReader r(std::span<const uint8_t>(buffer.data(), w.bytesUsed()));
    CHECK(readInputCmd(r) == cmd(-1, 0, kFireReleased, 37));
    CHECK_FALSE(r.failed());
}

TEST_CASE("command coding: a steer or throttle of -128 on the wire decodes as -127")
{
    std::array<uint8_t, 8> buffer{};
    BitWriter w(buffer);
    w.writeSigned(-128, 8);
    w.writeSigned(-128, 8);
    w.writeBits(kFireHeld, 3);
    BitReader r(std::span<const uint8_t>(buffer.data(), w.bytesUsed()));
    CHECK(readInputCmd(r) == cmd(-127, -127, kFireHeld));
    CHECK_FALSE(r.failed());
}

TEST_CASE("command coding: the reader takes a charge only after a release, and fails on a short stream")
{
    // buttons 0b011 with garbage after: the three bits are the buttons, and nothing more is read for them.
    const std::array<uint8_t, 4> bytes{0x10, 0x20, 0x03, 0xFF};
    BitReader r(std::span<const uint8_t>(bytes.data(), 3));
    CHECK(readInputCmd(r) == cmd(16, 32, kHeldPressed, 0));
    CHECK(r.bitsRemaining() == 5);

    const std::array<uint8_t, 3> truncated{0x10, 0x20, 0x04}; // a release, but its charge byte is missing
    BitReader cut(truncated);
    const InputCmd c = readInputCmd(cut);
    CHECK(cut.failed());
    (void)c;
}

TEST_CASE("inputs are canonical: steer, throttle, buttons and charge (m21)")
{
    CHECK(canonicalInput(cmd(-128, -128, 0, 0)) == cmd(-127, -127, 0, 0));
    CHECK(canonicalInput(cmd(127, -127, kHeldPressed, 0)) == cmd(127, -127, kHeldPressed, 0));
    // Bit 5 is no button; neither is bit 3. A charge without a release is not data.
    CHECK(canonicalInput(cmd(0, 0, 0x20 | kFireHeld, 9)) == cmd(0, 0, kFireHeld, 0));
    CHECK(canonicalInput(cmd(0, 0, 0xF8 | kFireReleased, 9)) == cmd(0, 0, kFireReleased, 9));
    // Already canonical stays as it is, and canonicalising twice changes nothing.
    const InputCmd odd = canonicalInput(cmd(-128, 5, 0xFF, 200));
    CHECK(odd == cmd(-127, 5, 0x07, 200));
    CHECK(canonicalInput(odd) == odd);

    // The writer never emits what the reader would change: the bytes of the raw command are those of its canonical
    // form.
    CHECK(commandBytes(cmd(-128, -128, 0x2F, 200)) == commandBytes(cmd(-127, -127, 0x07, 200)));
    CHECK(commandBytes(cmd(0, 0, 0x28 | kFireHeld, 99)) == commandBytes(cmd(0, 0, kFireHeld, 0)));
}

TEST_CASE("command coding: a command run costs one bit for each repeat, with the first in full")
{
    // Three of {50, 127, held}: 19 bits in full, then two "same" bits (bits 19 and 20): 0x19 in the last byte.
    const std::array<InputCmd, 3> same{cmd(50, 127, kFireHeld), cmd(50, 127, kFireHeld), cmd(50, 127, kFireHeld)};
    std::array<uint8_t, 8> buffer{};
    BitWriter w(buffer);
    writeCmdSeq(w, same);
    CHECK(w.bytesUsed() == 3);
    CHECK(std::vector<uint8_t>(buffer.begin(), buffer.begin() + 3) == bytesOf({0x32, 0x7F, 0x19}));

    std::array<InputCmd, 3> back{};
    BitReader r(std::span<const uint8_t>(buffer.data(), 3));
    CHECK(readCmdSeq(r, back));
    CHECK(back == same);

    // An empty run writes nothing and reads nothing.
    BitWriter none(buffer);
    writeCmdSeq(none, std::span<const InputCmd>{});
    CHECK(none.bytesUsed() == 0);
    BitReader nothing(std::span<const uint8_t>{});
    CHECK(readCmdSeq(nothing, std::span<InputCmd>{}));
}

TEST_CASE("command coding: a run round-trips, and a stream that is too short fails")
{
    std::array<InputCmd, 6> cmds{cmdFor(1), cmdFor(1), cmdFor(2), cmdFor(3), cmdFor(3), cmdFor(0)};
    std::array<uint8_t, 32> buffer{};
    BitWriter w(buffer);
    writeCmdSeq(w, cmds);
    std::array<InputCmd, 6> back{};
    BitReader r(std::span<const uint8_t>(buffer.data(), w.bytesUsed()));
    REQUIRE(readCmdSeq(r, back));
    CHECK(back == cmds);

    BitReader cut(std::span<const uint8_t>(buffer.data(), w.bytesUsed() - 3));
    std::array<InputCmd, 6> partial{};
    CHECK_FALSE(readCmdSeq(cut, partial));
}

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
