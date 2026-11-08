// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Bit-level reading and writing for the wire formats that pack below a byte (Task 7: inputs; Task 14: snapshots).
// The bit order is LSB-first: the first value written takes the low bits of byte 0, and a value that spans a byte
// boundary continues in the low bits of the next byte. Both sides work through the byte values, never through a wider
// word's memory, so the bytes are the same whatever the host's byte order (wire formats are little-endian and
// bit-exact). A writer zero-fills every byte as it first reaches it, so the unused high bits of the last byte are 0 and
// two equal streams are equal bytes.
//
// Both classes are built to be handed untrusted bytes. Neither can go outside its span: a write that does not fit, or
// a read past the end, sets a flag that stays set and does nothing else, so a decoder can read a whole message and
// check failed() once at the end, instead of after every field. A bit count outside 1..32 is a caller bug and fails the
// stream the same way.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace kr::net {

class BitWriter {
  public:
    // The writer starts at bit 0 of buffer's first byte and never writes outside buffer.
    explicit BitWriter(std::span<uint8_t> buffer) : buffer_(buffer) {}

    // The low `bits` bits of value (bits 1..32); anything above them is ignored. If they do not fit in what is left of
    // the buffer, nothing is written, and the writer is overflowed from then on: it writes nothing more, so what it
    // holds is always a complete prefix of the stream.
    void writeBits(uint32_t value, int bits);

    // value as `bits`-bit two's complement (bits 1..32). The caller keeps value in range; a value that does not fit
    // loses its high bits, as writeBits would.
    void writeSigned(int32_t value, int bits);

    void writeBool(bool b) { writeBits(b ? 1u : 0u, 1); }

    [[nodiscard]] bool overflowed() const { return failed_; }

    // Whole bytes holding what has been written: the last one is partly used when the bit count is not a multiple of 8.
    [[nodiscard]] size_t bytesUsed() const { return (bitPos_ + 7) / 8; }

  private:
    std::span<uint8_t> buffer_;
    size_t bitPos_ = 0;
    bool failed_ = false;
};

class BitReader {
  public:
    explicit BitReader(std::span<const uint8_t> buffer) : buffer_(buffer) {}

    // The reads advance the reader, so they are not [[nodiscard]]: skipping a field by reading it is legitimate.
    //
    // The next `bits` bits (bits 1..32) as an unsigned value. Past the end it returns 0 and sets failed(), consuming
    // nothing; once failed, every read returns 0.
    uint32_t readBits(int bits);

    // The next `bits` bits as a two's-complement value, sign-extended. -(2^(bits-1)) is a valid value here: the
    // reader does not know what a format reserves, so a format that forbids it checks for it itself.
    int32_t readSigned(int bits);

    bool readBool() { return readBits(1) != 0; }

    [[nodiscard]] bool failed() const { return failed_; }

    // The bits not yet read, counting the zero padding at the end of the last byte.
    [[nodiscard]] size_t bitsRemaining() const { return buffer_.size() * 8 - bitPos_; }

  private:
    std::span<const uint8_t> buffer_;
    size_t bitPos_ = 0;
    bool failed_ = false;
};

} // namespace kr::net
