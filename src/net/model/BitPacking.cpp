// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/model/BitPacking.hpp"

#include <algorithm>

namespace kr::net {

namespace {

constexpr int kMaxBits = 32;

[[nodiscard]] constexpr bool validWidth(int bits)
{
    return bits >= 1 && bits <= kMaxBits;
}

// The low `bits` bits set; the shift by 32 that a full word would need is undefined, so that case is spelled out.
[[nodiscard]] constexpr uint32_t lowMask(int bits)
{
    return bits >= kMaxBits ? ~0u : (1u << bits) - 1u;
}

} // namespace

void BitWriter::writeBits(uint32_t value, int bits)
{
    if (failed_ || !validWidth(bits) || bitPos_ + static_cast<size_t>(bits) > buffer_.size() * 8) {
        failed_ = true;
        return;
    }
    value &= lowMask(bits);
    while (bits > 0) {
        const size_t byteIndex = bitPos_ / 8;
        const int offset = static_cast<int>(bitPos_ % 8);
        const int take = std::min(8 - offset, bits);
        // A byte is zeroed when the stream first reaches it, so the caller's buffer needs no clearing and the padding
        // bits of the last byte are 0.
        if (offset == 0) {
            buffer_[byteIndex] = 0;
        }
        const uint32_t part = value & lowMask(take);
        buffer_[byteIndex] = static_cast<uint8_t>(buffer_[byteIndex] | (part << offset));
        value >>= take;
        bits -= take;
        bitPos_ += static_cast<size_t>(take);
    }
}

void BitWriter::writeSigned(int32_t value, int bits)
{
    // Two's complement in the low bits is exactly what writeBits keeps of the value's own bits.
    writeBits(static_cast<uint32_t>(value), bits);
}

uint32_t BitReader::readBits(int bits)
{
    if (failed_ || !validWidth(bits) || static_cast<size_t>(bits) > bitsRemaining()) {
        failed_ = true;
        return 0;
    }
    uint32_t value = 0;
    int got = 0;
    while (got < bits) {
        const size_t byteIndex = bitPos_ / 8;
        const int offset = static_cast<int>(bitPos_ % 8);
        const int take = std::min(8 - offset, bits - got);
        const uint32_t part = (uint32_t{buffer_[byteIndex]} >> offset) & lowMask(take);
        value |= part << got;
        got += take;
        bitPos_ += static_cast<size_t>(take);
    }
    return value;
}

int32_t BitReader::readSigned(int bits)
{
    const uint32_t raw = readBits(bits);
    if (failed_) {
        return 0;
    }
    // Flip the sign bit and subtract it: the unsigned wrap-around is the sign extension, and it needs no shift of a
    // negative value.
    const uint32_t sign = 1u << (bits - 1);
    return static_cast<int32_t>((raw ^ sign) - sign);
}

} // namespace kr::net
