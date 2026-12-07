// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What every peer agrees on before any bit-level format: the protocol's version, its message types, the handshake's
// byte layouts, and the protocol contract below. Every message starts with its MessageType byte. Tasks 7 and 14 hold
// the bit-level formats of the other messages. This header is a contract (Task 1b); it changes only through the
// coordinator.
//
// Protocol contract (protocol 2 since M3, which changed only the snapshot's bits: its match block and two event kinds,
// SnapshotCodec.hpp). Tasks 7, 9b, 14, 20 and 21 implement it.
//  1. Handshake, on Reliable. A client sends Hello once, on Connected. The server answers Welcome (the seat, its
//     current tick, the match seed, Hello's time echoed back) or Reject: MatchFull, or VersionMismatch when the
//     protocol version or the build fingerprint differs.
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

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace kr::net {

inline constexpr uint16_t kProtocolVersion = 2; // M3: the match block and KartWrecked, LootPicked (M3 Task 2)

// A snapshot's lead when the server has no sample (contract item 9). Samples saturate to [−127, 127], so none is
// ever mistaken for it.
inline constexpr int8_t kLeadUnknown = INT8_MIN;

// Every message's first byte.
enum class MessageType : uint8_t {
    Hello = 1,
    Welcome = 2,
    Reject = 3,
    InputUp = 4,
    Snapshot = 5,
    SnapshotPart = 6,
    InputRelay = 7
};

enum class RejectReason : uint8_t { MatchFull = 1, VersionMismatch = 2 };

// The handshake (contract item 1). Byte-aligned little-endian: the type byte, then the fields in declaration order.
// Hello is 15 bytes, Welcome 18 and Reject 2.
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
};

struct Reject {
    RejectReason reason{};
};

// The type of a packet: its first byte, when that is a MessageType; nullopt for an empty packet or an unknown type.
[[nodiscard]] std::optional<MessageType> peekType(std::span<const uint8_t> packet);

// encode writes m at the start of out and returns the number of bytes written, or 0, writing nothing, when out is too
// small. decode reads exactly one message: it returns false, leaving m unchanged, for a wrong type byte, a wrong size,
// or a value out of range (a seat >= sim::kMaxKarts, an unknown RejectReason). Decoders are where untrusted bytes
// become values, so they accept nothing that a later index or switch would have to distrust.
[[nodiscard]] std::size_t encode(const Hello& m, std::span<uint8_t> out);
[[nodiscard]] bool decode(std::span<const uint8_t> in, Hello& m);
[[nodiscard]] std::size_t encode(const Welcome& m, std::span<uint8_t> out);
[[nodiscard]] bool decode(std::span<const uint8_t> in, Welcome& m);
[[nodiscard]] std::size_t encode(const Reject& m, std::span<uint8_t> out);
[[nodiscard]] bool decode(std::span<const uint8_t> in, Reject& m);

} // namespace kr::net
