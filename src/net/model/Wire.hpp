// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What every peer agrees on before any bit-level format: the protocol's version, its message types, the handshake's
// byte layouts, and the protocol contract below. Every message starts with its MessageType byte. Tasks 7 and 14 hold
// the bit-level formats of the other messages. This header is a contract (Task 1b); it changes only through the
// coordinator.
//
// Protocol contract (protocol 2 since M3, which changed only the snapshot's bits: its match block and two event kinds,
// SnapshotCodec.hpp; protocol 3 since M5, which adds the lobby's messages and Welcome's match fields, below the match
// contract; protocol 4 since M6 (D17), which widens the snapshot's event kind, entity kind, wreck cause and pickup
// weapon to u4, and adds a kart's look to Join and the roster). Tasks 7, 9b, 14, 20 and 21 implement it.
//  1. Handshake, on Reliable. A client sends Hello once, on Connected. The server answers Welcome (the seat, its
//     current tick, the match seed, Hello's time echoed back, and since protocol 3 the match's arena, combat flag and
//     length) or Reject: MatchFull, or VersionMismatch when the protocol version or the build fingerprint differs.
//  2. Match start. The server's tick clock starts at tick 0 once MatchConfig::expectedSeats seats are occupied,
//     counting clients and server-driven seats. Before that, it sends nothing but handshake replies.
//  3. Server to client, from tick 0: one packet per tick to each joined client, with two exceptions.
//     - Even ticks: a Snapshot on Snapshots, which is a delta, or a full snapshot sent as 2–3 SnapshotParts.
//     - Odd ticks: an InputRelay on Inputs, sent even when it carries no inputs.
//     - Exception 1: a full snapshot is 2–3 SnapshotParts on the same tick.
//     - Exception 2: an even tick sends nothing to a client with no usable baseline (no ack yet, or an ack that has
//       left the ring) when its last full set went out less than its full-set gap ago: 1 s, or for a client that has
//       never acked, min(1 s, the outbox's resend timeout) (R19). That is normal for about one RTT after a join, and
//       it is counted in skippedSnapshots.
//     A snapshot is never skipped for size, and never omits world state: an oversize delta becomes a full snapshot in
//     parts (Task 14).
//  4. Client to server: nothing after Hello until the client's first complete snapshot, as until then it has no
//     predicted tick. After that, exactly one InputUp per predicted tick, on Inputs.
//  5. Acks. Each InputUp carries the newest complete snapshot tick the client has decoded: the server deltas against
//     that snapshot if its ring still holds it, and treats every event that snapshot carried as delivered. Each
//     snapshot carries the newest input tick the server holds for that client, and the client stops resending inputs
//     up to that tick.
//  6. Full snapshots: sent for the first snapshot after the start, and whenever the client's ack is not in the
//     server's ring; at most one per second per client, except as the oversize fallback (item 3) and R19's retry for a
//     client that has never acked (item 3); used only once all their parts have arrived.
//  7. Idle and loss. A seat whose client sends nothing keeps repeating its levels (sim::levelsOnly), and so does a
//     disconnected seat; M5 adds the lobby rules. A client that receives nothing for 2 s counts a stall; M1 reports
//     it, and M5 adds timeouts.
//  8. Events (Task 9b): sent once, resent when still unacked after RTT + 2 ticks, at most 32 per snapshot.
//  9. Lead. The server samples it once per tick, on the first InputUp whose newest input is that tick, saturated to
//     [−127, 127]. Snapshots report the minimum over the last 30 server ticks, or kLeadUnknown when there were none.
//     Clients ignore kLeadUnknown entirely and never store it.
// 10. RTT. Each InputUp carries the client's timeMs, and each snapshot echoes the newest one received as echoMs. The
//     client keeps a smoothed RTT from those echoes (RFC 6298, Task 21); the server's outbox learns its own RTT from
//     acks (Task 9b).
#pragma once

#include "sim/SimTypes.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/tools/BotHook.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace kr::net {

// 4: M6 D17. 5: v1.1, Sky Docks and Lava Isle changed shape. 6: v1.2, arena id 3 (Lock Yard), whose geometry every
// peer must share.
inline constexpr uint16_t kProtocolVersion = 6;

// A snapshot's lead when the server has no sample (contract item 9). Samples saturate to [−127, 127], so none is
// ever mistaken for it.
inline constexpr int8_t kLeadUnknown = INT8_MIN;

// Every message's first byte. Join to ReturnToLobby are the lobby's (protocol 3), all on Reliable.
enum class MessageType : uint8_t {
    Hello = 1,
    Welcome = 2,
    Reject = 3,
    InputUp = 4,
    Snapshot = 5,
    SnapshotPart = 6,
    InputRelay = 7,
    Join = 8,
    LobbyState = 9,
    Ready = 10,
    Settings = 11,
    StartMatch = 12,
    ReturnToLobby = 13
};

enum class RejectReason : uint8_t { MatchFull = 1, VersionMismatch = 2, BadPassword = 3, LobbyFull = 4, Kicked = 5 };

// Join ... ReturnToLobby: what the lobby layer keeps, and never hands the match (D4).
[[nodiscard]] bool isLobbyMessage(MessageType t);

inline constexpr std::size_t kNameBytes = 16, kPasswordBytes = 32, kServerNameBytes = 24;
using PlayerName = std::array<char, kNameBytes>; // printable ASCII, NUL-padded; all 16 bytes used means no NUL
using ServerName = std::array<char, kServerNameBytes>;
// M6 D23: a kart's look, game::KartLook's 4 bytes in its field order (paint, topper, wheels, reserved), so
// std::bit_cast converts either way. Bytes here, as a name is: a game clamps a look it receives (clampLook) before
// drawing it.
using KartLookBytes = std::array<uint8_t, 4>;

// D9: bytes outside 0x20-0x7E become '?', the ends are trimmed of spaces, at most kNameBytes; empty gives
// "PLAYER <slot + 1>".
[[nodiscard]] PlayerName sanitizeName(std::string_view raw, uint8_t slot);

// The handshake (contract item 1) and the lobby. Byte-aligned little-endian: the type byte, then the fields in
// declaration order (a nested struct's fields in place, an array's elements in order). Hello is 15 bytes, Welcome 24
// (18 before protocol 3) and Reject 2.
struct Hello {
    uint16_t protocolVersion = kProtocolVersion;
    // The sender sets buildFingerprint = core::kBuildFingerprint, and the server compares it with its own. This header
    // does not include core/BuildFingerprint.hpp; only the .cpp files that send or check Hello do, so that a source
    // edit, which changes the fingerprint, does not recompile all of kr_net (Task 1a review, Important 2).
    uint64_t buildFingerprint = 0;
    uint32_t clientTimeUs = 0; // the sender's clock, echoed back in Welcome for a first RTT sample
};

struct Welcome {
    uint8_t seat = 0; // < sim::kMaxKarts
    sim::Tick serverTick = 0;
    uint64_t matchSeed = 0;
    uint32_t echoClientTimeUs = 0;
    // Protocol 3 (D5): the match the server runs. The client checks arenaId and combat against its ClientConfig, and
    // matchTicks only when combat is on (with combat off the length has no effect).
    uint8_t arenaId = 0; // in ArenaIds
    bool combat = false;
    uint32_t matchTicks = sim::MatchRules{}.matchTicks; // B2: a hand-built Welcome matches ClientConfig{}
};

// Its 2 bytes are frozen for every later protocol (I7), so any version can read why it was refused.
struct Reject {
    RejectReason reason{};
};

// The lobby (protocol 3, D4-D9). Join's first 11 bytes (type, protocolVersion, buildFingerprint) are frozen for every
// later protocol (I7): peekJoinPrefix reads them before any size check.
struct Join { // 63 B (59 before protocol 4)
    uint16_t protocolVersion = kProtocolVersion;
    uint64_t buildFingerprint = 0;               // core::kBuildFingerprint, set by the sender as for Hello
    PlayerName name{};                           // as the player typed it: the server sanitises it
    std::array<char, kPasswordBytes> password{}; // NUL-padded
    KartLookBytes look{};                        // protocol 4: after the frozen prefix, never in it (D17)
};

struct LobbySettings {           // 6 B inside a message
    uint8_t arenaId = 0;         // in ArenaIds
    uint16_t matchSeconds = 180; // 10-600
    bool bots = true;
    sim::BotLevel botLevel = sim::BotLevel::Normal;
    uint8_t maxPlayers = 8; // 1-8: the humans; bots fill the rest
};

enum class RoomPhase : uint8_t { Lobby = 0, Countdown = 1, Match = 2 };

struct LobbySlot { // 23 B (19 before protocol 4)
    enum class Kind : uint8_t { Empty = 0, Human = 1, Bot = 2 };
    Kind kind = Kind::Empty;
    bool ready = false;
    bool host = false;
    PlayerName name{};
    KartLookBytes look{}; // protocol 4: a member's, from its Join; a bot's and an empty slot's are 0, the default
};

struct LobbyState { // 221 B (189 before protocol 4); each recipient gets its own `you`
    RoomPhase phase = RoomPhase::Lobby;
    uint16_t countdownTicks = 0;
    LobbySettings settings{};
    uint8_t you = 0; // the recipient's slot, < sim::kMaxKarts
    bool dedicated = true;
    bool password = false;
    ServerName serverName{};
    std::array<LobbySlot, sim::kMaxKarts> slots{}; // slot i is match seat i (D4)
};

struct ReadyMsg { // 2 B
    bool ready = false;
};

struct SettingsMsg { // 7 B; the host's, in the lobby phase only
    LobbySettings settings{};
};

struct StartMatch {      // 16 B
    uint8_t arenaId = 0; // in ArenaIds
    bool combat = true;
    uint32_t matchTicks = 0;
    uint64_t matchSeed = 0;
    uint8_t seat = 0; // the recipient's seat: its lobby slot, < sim::kMaxKarts
};

struct ReturnToLobbyMsg {}; // 1 B

// Join's frozen prefix (I7).
struct JoinPrefix {
    uint16_t protocolVersion = 0;
    uint64_t buildFingerprint = 0;
};

// The type of a packet: its first byte, when that is a MessageType; nullopt for an empty packet or an unknown type.
[[nodiscard]] std::optional<MessageType> peekType(std::span<const uint8_t> packet);

// The version and fingerprint of a Join of any size, protocol 3's or any other's: nullopt when the packet is not a
// Join or is shorter than 11 bytes. The server answers another version's Join with Reject{VersionMismatch} through it.
[[nodiscard]] std::optional<JoinPrefix> peekJoinPrefix(std::span<const uint8_t> packet);

// encode writes m at the start of out and returns the number of bytes written, or 0, writing nothing, when out is too
// small. decode reads exactly one message: it returns false, leaving m unchanged, for a wrong type byte, a wrong size,
// or a value out of range: a boolean other than 0 or 1, an enum value it does not name (RejectReason, BotLevel,
// RoomPhase, LobbySlot::Kind), an arena id not in ArenaIds, matchSeconds outside 10-600, maxPlayers outside 1-8, a
// seat or slot >= sim::kMaxKarts, StartMatch's matchTicks other than 10-600 whole seconds, and Welcome's outside 1 tick
// to 600 s. Decoders are where untrusted bytes become values, so they accept nothing that a later
// index or switch would have to distrust. Names and passwords are bytes: the server sanitises names (sanitizeName).
[[nodiscard]] std::size_t encode(const Hello& m, std::span<uint8_t> out);
[[nodiscard]] bool decode(std::span<const uint8_t> in, Hello& m);
[[nodiscard]] std::size_t encode(const Welcome& m, std::span<uint8_t> out);
[[nodiscard]] bool decode(std::span<const uint8_t> in, Welcome& m);
[[nodiscard]] std::size_t encode(const Reject& m, std::span<uint8_t> out);
[[nodiscard]] bool decode(std::span<const uint8_t> in, Reject& m);
[[nodiscard]] std::size_t encode(const Join& m, std::span<uint8_t> out);
[[nodiscard]] bool decode(std::span<const uint8_t> in, Join& m);
[[nodiscard]] std::size_t encode(const LobbyState& m, std::span<uint8_t> out);
[[nodiscard]] bool decode(std::span<const uint8_t> in, LobbyState& m);
[[nodiscard]] std::size_t encode(const ReadyMsg& m, std::span<uint8_t> out);
[[nodiscard]] bool decode(std::span<const uint8_t> in, ReadyMsg& m);
[[nodiscard]] std::size_t encode(const SettingsMsg& m, std::span<uint8_t> out);
[[nodiscard]] bool decode(std::span<const uint8_t> in, SettingsMsg& m);
[[nodiscard]] std::size_t encode(const StartMatch& m, std::span<uint8_t> out);
[[nodiscard]] bool decode(std::span<const uint8_t> in, StartMatch& m);
[[nodiscard]] std::size_t encode(const ReturnToLobbyMsg& m, std::span<uint8_t> out);
[[nodiscard]] bool decode(std::span<const uint8_t> in, ReturnToLobbyMsg& m);

} // namespace kr::net
