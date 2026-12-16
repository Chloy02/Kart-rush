// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Bit packing and the command coding (Task 7). BitWriter and BitReader: the LSB-first layout pinned by hand-derived
// bytes, an exact round trip over random widths, and the two properties that make them safe to hand untrusted bytes:
// a read past the end returns 0 and fails, and a write that does not fit changes nothing. Then the command that is
// built on them, with its layout pinned and its run coding. The InputUp and InputRelay messages are in
// InputMessagesTest.cpp, and the input buffers in InputPipelineTest.cpp.
#include "net/model/BitPacking.hpp"

#include "core/Rng.hpp"
#include "net/model/InputPipeline.hpp"
#include "sim/SimTypes.hpp"
#include "support/InputTestSupport.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <span>
#include <vector>

using namespace kr::net;
using kr::core::Rng;
using kr::sim::InputCmd;
using kr::sim::kFireHeld;
using kr::sim::kFireReleased;
using kr::test::bytesOf;
using kr::test::cmd;
using kr::test::cmdFor;
using kr::test::kHeldPressed;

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

// One command's bytes as writeInputCmd writes them.
std::vector<uint8_t> commandBytes(InputCmd c)
{
    std::array<uint8_t, 8> buffer{};
    BitWriter w(buffer);
    writeInputCmd(w, c);
    return std::vector<uint8_t>(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(w.bytesUsed()));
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

TEST_CASE("protocol 4's u4 codes hold their new maxima, which a u3 loses (M6 D17, review B5)")
{
    // Event kind 15 (the field's top), entity kind 9 (the Sentry), cause 9 (Shatter), weapon 8 (the Sentry).
    for (const uint32_t v : {15u, 9u, 9u, 8u}) {
        std::array<uint8_t, 2> buffer{};
        BitWriter w(buffer);
        w.writeBits(v, 4);
        w.writeBits(v, 3);
        BitReader r(buffer);
        CHECK(r.readBits(4) == v);
        CHECK(r.readBits(3) == (v & 7u)); // protocol 3's width: the Sentry would arrive as 1, Shatter as Stinger
        CHECK_FALSE(r.failed());
    }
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
} // TEST_SUITE("net/inputs")
