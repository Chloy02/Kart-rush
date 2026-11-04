// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/model/Wire.hpp"

#include <concepts>

namespace kr::net {

namespace {

// The type byte, then the fields.
constexpr std::size_t kHelloBytes = 1 + 2 + 8 + 4;
constexpr std::size_t kWelcomeBytes = 1 + 1 + 4 + 8 + 4;
constexpr std::size_t kRejectBytes = 1 + 1;

// Little-endian, byte by byte, so that the layout is the same whatever the host's byte order. The callers check the
// size first, so neither ever goes past its span.
class ByteWriter {
  public:
    explicit ByteWriter(std::span<uint8_t> out) : out_(out) {}

    template <std::unsigned_integral T> void put(T value)
    {
        for (std::size_t i = 0; i < sizeof(T); ++i) {
            out_[at_++] = static_cast<uint8_t>(value >> (8 * i));
        }
    }

    [[nodiscard]] std::size_t written() const { return at_; }

  private:
    std::span<uint8_t> out_;
    std::size_t at_ = 0;
};

class ByteReader {
  public:
    explicit ByteReader(std::span<const uint8_t> in) : in_(in) {}

    template <std::unsigned_integral T> [[nodiscard]] T get()
    {
        uint64_t value = 0;
        for (std::size_t i = 0; i < sizeof(T); ++i) {
            value |= uint64_t{in_[at_++]} << (8 * i);
        }
        return static_cast<T>(value);
    }

  private:
    std::span<const uint8_t> in_;
    std::size_t at_ = 0;
};

[[nodiscard]] constexpr uint8_t typeByte(MessageType type)
{
    return static_cast<uint8_t>(type);
}

// Whether `in` has exactly the size of one `type` message and starts with its type byte.
[[nodiscard]] bool isMessage(std::span<const uint8_t> in, MessageType type, std::size_t size)
{
    return in.size() == size && in[0] == typeByte(type);
}

} // namespace

std::optional<MessageType> peekType(std::span<const uint8_t> packet)
{
    // The types are numbered from Hello to InputRelay without a gap.
    if (packet.empty() || packet[0] < typeByte(MessageType::Hello) || packet[0] > typeByte(MessageType::InputRelay)) {
        return std::nullopt;
    }
    return static_cast<MessageType>(packet[0]);
}

std::size_t encode(const Hello& m, std::span<uint8_t> out)
{
    if (out.size() < kHelloBytes) {
        return 0;
    }
    ByteWriter writer(out);
    writer.put(typeByte(MessageType::Hello));
    writer.put(m.protocolVersion);
    writer.put(m.buildFingerprint);
    writer.put(m.clientTimeUs);
    return writer.written();
}

bool decode(std::span<const uint8_t> in, Hello& m)
{
    if (!isMessage(in, MessageType::Hello, kHelloBytes)) {
        return false;
    }
    ByteReader reader(in.subspan(1));
    Hello decoded;
    decoded.protocolVersion = reader.get<uint16_t>();
    decoded.buildFingerprint = reader.get<uint64_t>();
    decoded.clientTimeUs = reader.get<uint32_t>();
    m = decoded;
    return true;
}

std::size_t encode(const Welcome& m, std::span<uint8_t> out)
{
    if (out.size() < kWelcomeBytes) {
        return 0;
    }
    ByteWriter writer(out);
    writer.put(typeByte(MessageType::Welcome));
    writer.put(m.seat);
    writer.put(m.serverTick);
    writer.put(m.matchSeed);
    writer.put(m.echoClientTimeUs);
    return writer.written();
}

bool decode(std::span<const uint8_t> in, Welcome& m)
{
    if (!isMessage(in, MessageType::Welcome, kWelcomeBytes)) {
        return false;
    }
    ByteReader reader(in.subspan(1));
    Welcome decoded;
    decoded.seat = reader.get<uint8_t>();
    decoded.serverTick = reader.get<sim::Tick>();
    decoded.matchSeed = reader.get<uint64_t>();
    decoded.echoClientTimeUs = reader.get<uint32_t>();
    // The client indexes its per-seat state with it.
    if (decoded.seat >= sim::kMaxKarts) {
        return false;
    }
    m = decoded;
    return true;
}

std::size_t encode(const Reject& m, std::span<uint8_t> out)
{
    if (out.size() < kRejectBytes) {
        return 0;
    }
    ByteWriter writer(out);
    writer.put(typeByte(MessageType::Reject));
    writer.put(static_cast<uint8_t>(m.reason));
    return writer.written();
}

bool decode(std::span<const uint8_t> in, Reject& m)
{
    if (!isMessage(in, MessageType::Reject, kRejectBytes)) {
        return false;
    }
    const auto reason = static_cast<RejectReason>(in[1]);
    if (reason != RejectReason::MatchFull && reason != RejectReason::VersionMismatch) {
        return false;
    }
    m.reason = reason;
    return true;
}

} // namespace kr::net
