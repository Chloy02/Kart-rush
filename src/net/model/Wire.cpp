// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/model/Wire.hpp"

#include "net/model/ArenaIds.hpp"

#include <algorithm>
#include <cassert>
#include <concepts>
#include <string>
#include <type_traits>

namespace kr::net {

namespace {

// The type byte, then the fields.
constexpr std::size_t kHelloBytes = 1 + 2 + 8 + 4;
constexpr std::size_t kWelcomeBytes = 1 + 1 + 4 + 8 + 4 + 1 + 1 + 4;
constexpr std::size_t kRejectBytes = 1 + 1;
constexpr std::size_t kJoinPrefixBytes = 1 + 2 + 8; // frozen (I7)
constexpr std::size_t kLookBytes = std::tuple_size_v<KartLookBytes>;
constexpr std::size_t kJoinBytes = kJoinPrefixBytes + kNameBytes + kPasswordBytes + kLookBytes;
constexpr std::size_t kSettingsFieldBytes = 1 + 2 + 1 + 1 + 1;
constexpr std::size_t kSlotBytes = 1 + 1 + 1 + kNameBytes + kLookBytes;
constexpr std::size_t kLobbyStateBytes =
    1 + 1 + 2 + kSettingsFieldBytes + 1 + 1 + 1 + kServerNameBytes + sim::kMaxKarts * kSlotBytes;
constexpr std::size_t kReadyBytes = 1 + 1;
constexpr std::size_t kSettingsBytes = 1 + kSettingsFieldBytes;
constexpr std::size_t kStartMatchBytes = 1 + 1 + 1 + 4 + 8 + 1;
constexpr std::size_t kReturnToLobbyBytes = 1;
static_assert(kWelcomeBytes == 24 && kJoinBytes == 63 && kLobbyStateBytes == 221 && kSettingsBytes == 7 &&
              kStartMatchBytes == 16);

constexpr uint16_t kMinMatchSeconds = 10, kMaxMatchSeconds = 600;
constexpr uint32_t kMaxMatchTicks = uint32_t{kMaxMatchSeconds} * sim::kTickHz;

// Little-endian, byte by byte, so that the layout is the same whatever the host's byte order. The callers check the
// size first, so neither ever goes past its span. Each also takes a field by reference (operator()), so that one
// fields() list per message serves both directions.
class ByteWriter {
  public:
    explicit ByteWriter(std::span<uint8_t> out) : out_(out) {}

    template <std::unsigned_integral T> void put(T value)
    {
        for (std::size_t i = 0; i < sizeof(T); ++i) {
            out_[at_++] = static_cast<uint8_t>(value >> (8 * i));
        }
    }

    template <std::unsigned_integral T>
        requires(!std::same_as<T, bool>)
    void operator()(const T& value)
    {
        put(value);
    }
    void operator()(const bool& value) { put(static_cast<uint8_t>(value ? 1 : 0)); }
    template <typename E>
        requires std::is_enum_v<E>
    void operator()(const E& value)
    {
        put(static_cast<std::underlying_type_t<E>>(value));
    }
    // Text and other byte arrays (names, passwords, looks), byte for byte.
    template <typename C, std::size_t N>
        requires(sizeof(C) == 1)
    void operator()(const std::array<C, N>& bytes)
    {
        for (const C c : bytes) {
            put(static_cast<uint8_t>(c));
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

    template <std::unsigned_integral T>
        requires(!std::same_as<T, bool>)
    void operator()(T& value)
    {
        value = get<T>();
    }
    // Only 0 and 1 are booleans: anything else makes the whole message invalid.
    void operator()(bool& value)
    {
        const auto byte = get<uint8_t>();
        valid_ = valid_ && byte <= 1;
        value = byte == 1;
    }
    // Any byte fits a u8-based enum; whether it names a value is the message's valid() check.
    template <typename E>
        requires std::is_enum_v<E>
    void operator()(E& value)
    {
        value = static_cast<E>(get<std::underlying_type_t<E>>());
    }
    template <typename C, std::size_t N>
        requires(sizeof(C) == 1)
    void operator()(std::array<C, N>& bytes)
    {
        for (C& c : bytes) {
            c = static_cast<C>(get<uint8_t>());
        }
    }

    [[nodiscard]] bool valid() const { return valid_; }
    [[nodiscard]] std::size_t read() const { return at_; }

  private:
    std::span<const uint8_t> in_;
    std::size_t at_ = 0;
    bool valid_ = true;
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

// ---- each message's fields, in wire order, and what makes it valid ----

template <typename IO> void fields(IO& io, Welcome& m)
{
    io(m.seat);
    io(m.serverTick);
    io(m.matchSeed);
    io(m.echoClientTimeUs);
    io(m.arenaId);
    io(m.combat);
    io(m.matchTicks);
}

template <typename IO> void fields(IO& io, Join& m)
{
    io(m.protocolVersion);
    io(m.buildFingerprint);
    io(m.name);
    io(m.password);
    io(m.look);
}

template <typename IO> void fields(IO& io, LobbySettings& m)
{
    io(m.arenaId);
    io(m.matchSeconds);
    io(m.bots);
    io(m.botLevel);
    io(m.maxPlayers);
}

template <typename IO> void fields(IO& io, LobbySlot& m)
{
    io(m.kind);
    io(m.ready);
    io(m.host);
    io(m.name);
    io(m.look);
}

template <typename IO> void fields(IO& io, LobbyState& m)
{
    io(m.phase);
    io(m.countdownTicks);
    fields(io, m.settings);
    io(m.you);
    io(m.dedicated);
    io(m.password);
    io(m.serverName);
    for (LobbySlot& slot : m.slots) {
        fields(io, slot);
    }
}

template <typename IO> void fields(IO& io, ReadyMsg& m)
{
    io(m.ready);
}

template <typename IO> void fields(IO& io, SettingsMsg& m)
{
    fields(io, m.settings);
}

template <typename IO> void fields(IO& io, StartMatch& m)
{
    io(m.arenaId);
    io(m.combat);
    io(m.matchTicks);
    io(m.matchSeed);
    io(m.seat);
}

template <typename IO> void fields(IO& /*io*/, ReturnToLobbyMsg& /*m*/) {}

// The ranges of Wire.hpp's decode contract; the reader has already checked every boolean.
[[nodiscard]] bool knownArena(uint8_t id)
{
    return std::ranges::any_of(arenaTable(), [id](const ArenaEntry& e) { return e.id == id; });
}

[[nodiscard]] bool isSeat(uint8_t seat)
{
    return seat < sim::kMaxKarts;
}

[[nodiscard]] bool valid(const Welcome& m)
{
    // The client indexes its per-seat state with the seat. The length is 1 tick to 600 s, not the lobby's 10-600 s:
    // the tools' matches (sim-match, the harness) may be shorter, and a lobby client also refuses a Welcome whose
    // length is not its StartMatch's (M7).
    return isSeat(m.seat) && knownArena(m.arenaId) && m.matchTicks >= 1 && m.matchTicks <= kMaxMatchTicks;
}

[[nodiscard]] bool valid(const Join& /*m*/)
{
    return true; // names and passwords are bytes; the server sanitises the name (D9)
}

[[nodiscard]] bool valid(const LobbySettings& m)
{
    return knownArena(m.arenaId) && m.matchSeconds >= kMinMatchSeconds && m.matchSeconds <= kMaxMatchSeconds &&
           m.botLevel <= sim::BotLevel::Hard && m.maxPlayers >= 1 && m.maxPlayers <= sim::kMaxKarts;
}

[[nodiscard]] bool valid(const LobbyState& m)
{
    return m.phase <= RoomPhase::Match && valid(m.settings) && isSeat(m.you) &&
           std::all_of(m.slots.begin(), m.slots.end(),
                       [](const LobbySlot& slot) { return slot.kind <= LobbySlot::Kind::Bot; });
}

[[nodiscard]] bool valid(const ReadyMsg& /*m*/)
{
    return true;
}

[[nodiscard]] bool valid(const SettingsMsg& m)
{
    return valid(m.settings);
}

[[nodiscard]] bool valid(const StartMatch& m)
{
    // M7: what a room sends, matchSeconds 10-600 in ticks; 0 would end the match at once, a huge value never.
    return knownArena(m.arenaId) && isSeat(m.seat) && m.matchTicks % sim::kTickHz == 0 &&
           m.matchTicks >= uint32_t{kMinMatchSeconds} * sim::kTickHz && m.matchTicks <= kMaxMatchTicks;
}

[[nodiscard]] bool valid(const ReturnToLobbyMsg& /*m*/)
{
    return true;
}

template <typename M> std::size_t encodeMessage(M m, MessageType type, std::size_t size, std::span<uint8_t> out)
{
    if (out.size() < size) {
        return 0;
    }
    ByteWriter writer(out);
    writer.put(typeByte(type));
    fields(writer, m);
    assert(writer.written() == size);
    return writer.written();
}

template <typename M> bool decodeMessage(std::span<const uint8_t> in, M& m, MessageType type, std::size_t size)
{
    if (!isMessage(in, type, size)) {
        return false;
    }
    ByteReader reader(in.subspan(1));
    M decoded;
    fields(reader, decoded);
    assert(reader.read() == size - 1);
    if (!reader.valid() || !valid(decoded)) {
        return false;
    }
    m = decoded;
    return true;
}

} // namespace

std::optional<MessageType> peekType(std::span<const uint8_t> packet)
{
    // The types are numbered from Hello to ReturnToLobby without a gap.
    if (packet.empty() || packet[0] < typeByte(MessageType::Hello) ||
        packet[0] > typeByte(MessageType::ReturnToLobby)) {
        return std::nullopt;
    }
    return static_cast<MessageType>(packet[0]);
}

bool isLobbyMessage(MessageType t)
{
    return t >= MessageType::Join && t <= MessageType::ReturnToLobby;
}

PlayerName sanitizeName(std::string_view raw, uint8_t slot)
{
    std::string name(raw);
    std::replace_if(name.begin(), name.end(), [](char c) { return c < 0x20 || c > 0x7E; }, '?');
    const auto trim = [&name] {
        name.erase(name.find_last_not_of(' ') + 1); // npos + 1 is 0: a name of spaces erases to empty
        name.erase(0, name.find_first_not_of(' '));
    };
    trim();
    name.resize(std::min(name.size(), kNameBytes));
    trim(); // a cut can end on a space
    if (name.empty()) {
        name = "PLAYER " + std::to_string(slot + 1);
    }
    PlayerName out{};
    std::copy_n(name.begin(), std::min(name.size(), kNameBytes), out.begin());
    return out;
}

std::optional<JoinPrefix> peekJoinPrefix(std::span<const uint8_t> packet)
{
    // Before any size check (I7): another protocol's Join may be longer or shorter than this one's.
    if (packet.size() < kJoinPrefixBytes || packet[0] != typeByte(MessageType::Join)) {
        return std::nullopt;
    }
    ByteReader reader(packet.subspan(1));
    JoinPrefix prefix;
    prefix.protocolVersion = reader.get<uint16_t>();
    prefix.buildFingerprint = reader.get<uint64_t>();
    return prefix;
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
    return encodeMessage(m, MessageType::Welcome, kWelcomeBytes, out);
}

bool decode(std::span<const uint8_t> in, Welcome& m)
{
    return decodeMessage(in, m, MessageType::Welcome, kWelcomeBytes);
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
    if (reason < RejectReason::MatchFull || reason > RejectReason::Kicked) {
        return false;
    }
    m.reason = reason;
    return true;
}

std::size_t encode(const Join& m, std::span<uint8_t> out)
{
    return encodeMessage(m, MessageType::Join, kJoinBytes, out);
}

bool decode(std::span<const uint8_t> in, Join& m)
{
    return decodeMessage(in, m, MessageType::Join, kJoinBytes);
}

std::size_t encode(const LobbyState& m, std::span<uint8_t> out)
{
    return encodeMessage(m, MessageType::LobbyState, kLobbyStateBytes, out);
}

bool decode(std::span<const uint8_t> in, LobbyState& m)
{
    return decodeMessage(in, m, MessageType::LobbyState, kLobbyStateBytes);
}

std::size_t encode(const ReadyMsg& m, std::span<uint8_t> out)
{
    return encodeMessage(m, MessageType::Ready, kReadyBytes, out);
}

bool decode(std::span<const uint8_t> in, ReadyMsg& m)
{
    return decodeMessage(in, m, MessageType::Ready, kReadyBytes);
}

std::size_t encode(const SettingsMsg& m, std::span<uint8_t> out)
{
    return encodeMessage(m, MessageType::Settings, kSettingsBytes, out);
}

bool decode(std::span<const uint8_t> in, SettingsMsg& m)
{
    return decodeMessage(in, m, MessageType::Settings, kSettingsBytes);
}

std::size_t encode(const StartMatch& m, std::span<uint8_t> out)
{
    return encodeMessage(m, MessageType::StartMatch, kStartMatchBytes, out);
}

bool decode(std::span<const uint8_t> in, StartMatch& m)
{
    return decodeMessage(in, m, MessageType::StartMatch, kStartMatchBytes);
}

std::size_t encode(const ReturnToLobbyMsg& m, std::span<uint8_t> out)
{
    return encodeMessage(m, MessageType::ReturnToLobby, kReturnToLobbyBytes, out);
}

bool decode(std::span<const uint8_t> in, ReturnToLobbyMsg& m)
{
    return decodeMessage(in, m, MessageType::ReturnToLobby, kReturnToLobbyBytes);
}

} // namespace kr::net
