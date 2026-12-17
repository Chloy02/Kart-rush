// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Protocol 3 (M5 Task 1): the lobby's messages and Welcome's match fields, their decoders at the trust boundary (exact
// sizes, booleans 0 or 1, enums and arena ids in range, a fuzz of mutated packets), Join's frozen prefix (I7),
// sanitizeName (D9), the arena ids (D8), onlineRules (I1), the match digests (D18) and the server's Welcome fill.
// Protocol 4 (M6 Task 15, D17): the look bytes in Join and the roster, arena ids 1 and 2, and v1's online rules.
// Protocol 6 (v1.2 Task 2): arena id 3, Lock Yard.
#include "core/Rng.hpp"
#include "net/model/ArenaIds.hpp"
#include "net/model/OnlineRules.hpp"
#include "net/model/Wire.hpp"
#include "net/server/MatchServer.hpp"
#include "net/tools/MatchDigest.hpp"
#include "net/transport/Transport.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/match/MatchState.hpp"
#include "sim/tools/BotHook.hpp"
#include "sim/world/Arenas.hpp"
#include "support/MatchServerTestSupport.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace kr::net;
namespace sim = kr::sim;

namespace {

using Bytes = std::vector<uint8_t>;

template <typename Message> Bytes encoded(const Message& m)
{
    std::array<uint8_t, kMaxPacketPayload> buffer{};
    const std::size_t size = encode(m, buffer);
    return {buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(size)};
}

// Decodes `bytes` as a Message and encodes the result again: the bytes back when the decode succeeded, else nothing.
// Encoders write only canonical bytes (a boolean as 0 or 1), so getting the input back proves the decode kept every
// field.
template <typename Message> std::optional<Bytes> roundTrip(const Bytes& bytes)
{
    Message m;
    if (!decode(bytes, m)) {
        return std::nullopt;
    }
    return encoded(m);
}

template <std::size_t N> std::array<char, N> text(std::string_view s)
{
    std::array<char, N> out{};
    std::copy_n(s.begin(), std::min(s.size(), N), out.begin());
    return out;
}

std::string_view textOf(const PlayerName& n)
{
    return {n.data(), static_cast<std::size_t>(std::find(n.begin(), n.end(), '\0') - n.begin())};
}

LobbySettings sampleSettings()
{
    LobbySettings s;
    s.arenaId = 0;
    s.matchSeconds = 0x012C; // 300
    s.bots = false;
    s.botLevel = sim::BotLevel::Hard;
    s.maxPlayers = 6;
    return s;
}

Join sampleJoin()
{
    Join j;
    j.protocolVersion = kProtocolVersion;
    j.buildFingerprint = 0x0A09080706050403;
    j.name = text<kNameBytes>("alice");
    j.password = text<kPasswordBytes>("hunter2");
    j.look = {5, 3, 2, 0}; // M6: Cobalt, Crest, Disc
    return j;
}

LobbyState sampleLobby()
{
    LobbyState s;
    s.phase = RoomPhase::Countdown;
    s.countdownTicks = 0x0201;
    s.settings = sampleSettings();
    s.you = 7;
    s.dedicated = false;
    s.password = true;
    s.serverName = text<kServerNameBytes>("Friday night");
    s.slots[0] = {LobbySlot::Kind::Human, true, true, text<kNameBytes>("alice"), {5, 3, 2, 0}};
    s.slots[3] = {LobbySlot::Kind::Bot, true, false, text<kNameBytes>("BOT 4")};
    s.slots[7] = {LobbySlot::Kind::Human, false, false, text<kNameBytes>("sixteen-letters!"), {9, 1, 1, 0xA5}};
    return s;
}

StartMatch sampleStart()
{
    StartMatch s;
    s.arenaId = 0;
    s.combat = true;
    s.matchTicks = 0x8CA0; // 600 s, the longest (M7: the old 0x05040302 is out of range now)
    s.matchSeed = 0x0D0C0B0A09080706;
    s.seat = 7;
    return s;
}

bool knownArena(uint8_t id)
{
    return std::ranges::any_of(arenaTable(), [id](const ArenaEntry& e) { return e.id == id; });
}

// What a decoder may let through (Global Constraints, security item 1), checked from outside the decoder.
bool inRange(const LobbySettings& s)
{
    return knownArena(s.arenaId) && s.matchSeconds >= 10 && s.matchSeconds <= 600 &&
           static_cast<uint8_t>(s.botLevel) <= 2 && s.maxPlayers >= 1 && s.maxPlayers <= 8;
}

bool inRange(const LobbyState& s)
{
    return static_cast<uint8_t>(s.phase) <= 2 && inRange(s.settings) && s.you < sim::kMaxKarts &&
           std::all_of(
               s.slots.begin(), s.slots.end(),
               [](const LobbySlot& slot) { return static_cast<uint8_t>(slot.kind) <= 2; });
}

bool inRange(const StartMatch& s)
{
    return knownArena(s.arenaId) && s.seat < sim::kMaxKarts && s.matchTicks % 60 == 0 && s.matchTicks >= 600 &&
           s.matchTicks <= 36'000;
}

bool inRange(const Welcome& w)
{
    return knownArena(w.arenaId) && w.seat < sim::kMaxKarts && w.matchTicks >= 1 && w.matchTicks <= 36'000;
}

bool inRange(const Reject& r)
{
    return static_cast<uint8_t>(r.reason) >= 1 && static_cast<uint8_t>(r.reason) <= 5;
}

// Every decoder of protocol 3's new and changed messages, run on `bytes`. Each one that accepts must give in-range
// values that encode back to the same bytes. Returns how many accepted.
int decodeWithEvery(const Bytes& bytes)
{
    int accepted = 0;
    const auto check = [&]<typename M>(M m, auto valid) {
        if (decode(bytes, m)) {
            ++accepted;
            CHECK(valid(m));
            CHECK(encoded(m) == bytes);
        }
    };
    check(Welcome{}, [](const Welcome& m) { return inRange(m); });
    check(Reject{}, [](const Reject& m) { return inRange(m); });
    check(Join{}, [](const Join&) { return true; }); // names and passwords are bytes: the server sanitises
    check(LobbyState{}, [](const LobbyState& m) { return inRange(m); });
    check(ReadyMsg{}, [](const ReadyMsg&) { return true; });
    check(SettingsMsg{}, [](const SettingsMsg& m) { return inRange(m.settings); });
    check(StartMatch{}, [](const StartMatch& m) { return inRange(m); });
    check(ReturnToLobbyMsg{}, [](const ReturnToLobbyMsg&) { return true; });
    return accepted;
}

} // namespace

TEST_SUITE("net/lobby-wire") {
TEST_CASE("every lobby message round-trips at its stated size")
{
    const Bytes join = encoded(sampleJoin());
    const Bytes lobby = encoded(sampleLobby());
    const Bytes ready = encoded(ReadyMsg{true});
    const Bytes settings = encoded(SettingsMsg{sampleSettings()});
    const Bytes start = encoded(sampleStart());
    const Bytes back = encoded(ReturnToLobbyMsg{});
    REQUIRE(join.size() == 63);   // re-pin, M6 D17: 59 + the 4 look bytes after the password
    REQUIRE(lobby.size() == 221); // re-pin, M6 D17: 189 + 8 slots x 4 look bytes
    REQUIRE(ready.size() == 2);
    REQUIRE(settings.size() == 7);
    REQUIRE(start.size() == 16);
    REQUIRE(back.size() == 1);

    CHECK(roundTrip<Join>(join) == join);
    CHECK(roundTrip<LobbyState>(lobby) == lobby);
    CHECK(roundTrip<ReadyMsg>(ready) == ready);
    CHECK(roundTrip<SettingsMsg>(settings) == settings);
    CHECK(roundTrip<StartMatch>(start) == start);
    CHECK(roundTrip<ReturnToLobbyMsg>(back) == back);

    // Byte-aligned little-endian, the fields in declaration order.
    CHECK(settings == Bytes{11, 0, 0x2C, 0x01, 0, 2, 6});
    CHECK(start == Bytes{12, 0, 1, 0xA0, 0x8C, 0, 0, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 7});
    CHECK(ready == Bytes{10, 1});
    CHECK(back == Bytes{13});
    CHECK(Bytes(join.begin(), join.begin() + 11) ==
          Bytes{8, kProtocolVersion & 0xFF, kProtocolVersion >> 8, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A});
    CHECK(join[11] == 'a');
    CHECK(join[27] == 'h');                                           // the password follows the 16 name bytes
    CHECK(Bytes(join.begin() + 59, join.end()) == Bytes{5, 3, 2, 0}); // M6: the look follows the 32 password bytes
    CHECK(lobby[0] == 9);
    CHECK(lobby[1] == 1);                                                   // Countdown
    CHECK(lobby[221 - 23] == static_cast<uint8_t>(LobbySlot::Kind::Human)); // slot 7 is last, 23 B (re-pin, M6)
    CHECK(Bytes(lobby.end() - 4, lobby.end()) == Bytes{9, 1, 1, 0xA5});     // its look ends it, as opaque bytes

    LobbyState decoded;
    REQUIRE(decode(lobby, decoded));
    CHECK(decoded.you == 7);
    CHECK(decoded.slots[3].kind == LobbySlot::Kind::Bot);
    CHECK(textOf(decoded.slots[7].name) == "sixteen-letters!");
    CHECK(decoded.slots[0].look == KartLookBytes{5, 3, 2, 0}); // M6 D17: the look round-trips in the roster
    CHECK(decoded.slots[3].look == KartLookBytes{});           // a bot's: the default look
    CHECK(decoded.slots[7].look == KartLookBytes{9, 1, 1, 0xA5});
    CHECK(decoded.settings.botLevel == sim::BotLevel::Hard);
    Join joinBack;
    REQUIRE(decode(join, joinBack));
    CHECK(joinBack.look == KartLookBytes{5, 3, 2, 0});
    StartMatch startBack;
    REQUIRE(decode(start, startBack));
    CHECK(startBack.matchSeed == sampleStart().matchSeed);

    for (const RejectReason reason : {RejectReason::BadPassword, RejectReason::LobbyFull, RejectReason::Kicked}) {
        const Bytes bytes = encoded(Reject{reason});
        CHECK(bytes == Bytes{3, static_cast<uint8_t>(reason)});
        CHECK(roundTrip<Reject>(bytes) == bytes);
    }
}

TEST_CASE("Welcome carries the match's arena, combat flag and length in 24 bytes")
{
    const Welcome defaults;
    CHECK(defaults.matchTicks == sim::MatchRules{}.matchTicks); // B2: a hand-built Welcome matches ClientConfig{}
    CHECK(defaults.arenaId == 0);
    CHECK_FALSE(defaults.combat);

    Welcome w;
    w.seat = 2;
    w.combat = true;
    w.matchTicks = 1200;
    const Bytes bytes = encoded(w);
    CHECK(bytes.size() == 24);
    Welcome back;
    REQUIRE(decode(bytes, back));
    CHECK(back.combat);
    CHECK(back.matchTicks == 1200);
    CHECK(back.arenaId == 0);
}

TEST_CASE("the decoders refuse a wrong size, a wrong type and every value out of range, and leave the output as it was")
{
    const auto refused = [](const Bytes& bytes) { return decodeWithEvery(bytes) == 0; };
    const auto mutated = [](Bytes bytes, std::size_t at, uint8_t value) {
        REQUIRE(at < bytes.size());
        bytes[at] = value;
        return bytes;
    };
    const auto resized = [](Bytes bytes, std::ptrdiff_t by) {
        bytes.resize(static_cast<std::size_t>(static_cast<std::ptrdiff_t>(bytes.size()) + by));
        return bytes;
    };

    const Bytes join = encoded(sampleJoin());
    const Bytes lobby = encoded(sampleLobby());
    const Bytes ready = encoded(ReadyMsg{true});
    const Bytes settings = encoded(SettingsMsg{sampleSettings()});
    const Bytes start = encoded(sampleStart());
    const Bytes back = encoded(ReturnToLobbyMsg{});
    Welcome welcome;
    welcome.combat = true;
    const Bytes welcomeBytes = encoded(welcome);
    REQUIRE(welcomeBytes.size() == 24);
    REQUIRE(lobby.size() == 221); // re-pin, M6 D17: the roster's look bytes
    REQUIRE(start.size() == 16);
    REQUIRE(settings.size() == 7);
    REQUIRE(join.size() == 63); // re-pin, M6 D17: Join's look bytes
    for (const Bytes* good : {&join, &lobby, &ready, &settings, &start, &back, &welcomeBytes}) {
        CHECK(refused(resized(*good, 1)));
        if (good->size() > 1) {
            CHECK(refused(resized(*good, -1)));
        }
        CHECK(refused(mutated(*good, 0, static_cast<uint8_t>(MessageType::Hello))));
        CHECK(refused(mutated(*good, 0, 14)));
    }
    CHECK(refused({}));

    // Booleans other than 0 or 1.
    CHECK(refused(mutated(ready, 1, 2)));
    CHECK(refused(mutated(settings, 4, 2)));      // bots
    CHECK(refused(mutated(start, 2, 2)));         // combat
    CHECK(refused(mutated(welcomeBytes, 19, 2))); // combat
    CHECK(refused(mutated(lobby, 11, 2)));        // dedicated
    CHECK(refused(mutated(lobby, 12, 2)));        // password
    CHECK(refused(mutated(lobby, 38, 2)));        // slot 0's ready
    CHECK(refused(mutated(lobby, 39, 2)));        // slot 0's host
    // Enums.
    CHECK(refused(mutated(settings, 5, 3)));     // botLevel
    CHECK(refused(mutated(lobby, 1, 3)));        // phase
    CHECK(refused(mutated(lobby, 37, 3)));       // slot 0's kind
    CHECK(refused(mutated(lobby, 221 - 23, 3))); // slot 7's kind (re-pin, M6: 23 B slots)
    CHECK(refused(Bytes{3, 0}));
    CHECK(refused(Bytes{3, 6}));
    // matchSeconds 10-600 and maxPlayers 1-8, in Settings and in LobbyState.
    for (const uint16_t seconds : {uint16_t{9}, uint16_t{601}, uint16_t{0}, uint16_t{0xFFFF}}) {
        CHECK(refused(
            mutated(mutated(settings, 2, static_cast<uint8_t>(seconds)), 3, static_cast<uint8_t>(seconds >> 8))));
        CHECK(
            refused(mutated(mutated(lobby, 5, static_cast<uint8_t>(seconds)), 6, static_cast<uint8_t>(seconds >> 8))));
    }
    for (const uint8_t players : {uint8_t{0}, uint8_t{9}, uint8_t{255}}) {
        CHECK(refused(mutated(settings, 6, players)));
        CHECK(refused(mutated(lobby, 9, players)));
    }
    // A seat or slot of 8.
    CHECK(refused(mutated(start, 15, 8)));
    CHECK(refused(mutated(lobby, 10, 8)));
    CHECK(refused(mutated(welcomeBytes, 1, 8)));
    // The unknown arena ids 4 (the first after v1.2's 3; re-pin, v1.2: 3 is Lock Yard) and 255.
    for (const uint8_t arena : {uint8_t{4}, uint8_t{255}}) {
        CHECK(refused(mutated(settings, 1, arena)));
        CHECK(refused(mutated(lobby, 4, arena)));
        CHECK(refused(mutated(start, 1, arena)));
        CHECK(refused(mutated(welcomeBytes, 18, arena)));
    }
    // M6's arenas and v1.2's are known: 1, 2 and 3 decode.
    for (const uint8_t arena : {uint8_t{1}, uint8_t{2}, uint8_t{3}}) {
        CHECK(roundTrip<SettingsMsg>(mutated(settings, 1, arena)).has_value());
        CHECK(roundTrip<LobbyState>(mutated(lobby, 4, arena)).has_value());
        CHECK(roundTrip<StartMatch>(mutated(start, 1, arena)).has_value());
        CHECK(roundTrip<Welcome>(mutated(welcomeBytes, 18, arena)).has_value());
    }

    // M7: StartMatch's matchTicks is 10-600 whole seconds (bytes 3-6); Welcome's 1 tick to 600 s (bytes 20-23).
    const auto ticks = [](Bytes bytes, std::size_t at, uint32_t value) {
        for (std::size_t i = 0; i < 4; ++i) {
            bytes[at + i] = static_cast<uint8_t>(value >> (8 * i));
        }
        return bytes;
    };
    for (const uint32_t value : {0u, 540u, 599u, 601u, 1'210u, 36'001u, 36'060u, 0xFFFF'FFFFu}) {
        CAPTURE(value);
        CHECK(refused(ticks(start, 3, value)));
    }
    for (const uint32_t value : {0u, 36'001u, 0xFFFF'FFFFu}) {
        CAPTURE(value);
        CHECK(refused(ticks(welcomeBytes, 20, value)));
    }
    for (const uint32_t value : {600u, 10'800u, 36'000u}) {
        CHECK(roundTrip<StartMatch>(ticks(start, 3, value)).has_value());
    }
    for (const uint32_t value : {1u, 540u, 36'000u}) { // the tools' shorter matches (sim-match, the harness)
        CHECK(roundTrip<Welcome>(ticks(welcomeBytes, 20, value)).has_value());
    }

    // The edges themselves are accepted.
    CHECK(roundTrip<SettingsMsg>(mutated(mutated(settings, 2, 10), 3, 0)).has_value());
    CHECK(roundTrip<SettingsMsg>(mutated(mutated(settings, 2, 0x58), 3, 0x02)).has_value()); // 600
    CHECK(roundTrip<SettingsMsg>(mutated(settings, 6, 1)).has_value());
    CHECK(roundTrip<SettingsMsg>(mutated(settings, 6, 8)).has_value());

    // A refused decode leaves its output as it was.
    StartMatch out = sampleStart();
    out.seat = 3;
    CHECK_FALSE(decode(mutated(start, 15, 8), out));
    CHECK(out.seat == 3);
    CHECK(out.matchSeed == sampleStart().matchSeed);
    LobbyState lobbyOut;
    lobbyOut.you = 5;
    CHECK_FALSE(decode(mutated(lobby, 9, 0), lobbyOut));
    CHECK(lobbyOut.you == 5);
    CHECK(lobbyOut.settings.maxPlayers == 8);
    SettingsMsg settingsOut;
    CHECK_FALSE(decode(mutated(settings, 5, 3), settingsOut));
    CHECK(settingsOut.settings.botLevel == sim::BotLevel::Normal);
    Join joinOut;
    CHECK_FALSE(decode(resized(join, -1), joinOut));
    CHECK(joinOut.name == PlayerName{});
}

TEST_CASE("peekJoinPrefix reads the frozen version and fingerprint of a Join of any size (I7)")
{
    Join j = sampleJoin();
    const Bytes join = encoded(j);
    REQUIRE(join.size() == 63); // re-pin, M6 D17: the look follows the password; the prefix is as it was
    const std::optional<JoinPrefix> prefix = peekJoinPrefix(join);
    REQUIRE(prefix.has_value());
    CHECK(prefix->protocolVersion == kProtocolVersion);
    CHECK(prefix->buildFingerprint == j.buildFingerprint);

    // A later protocol's longer Join, which this build cannot decode, still says what it is (re-pin, v1.2: 6 is ours).
    j.protocolVersion = 7; // a future protocol: 6 is ours since v1.2 (Lock Yard)
    Bytes future = encoded(j);
    future.resize(80, 0x5A);
    Join unused;
    CHECK_FALSE(decode(future, unused));
    const std::optional<JoinPrefix> futurePrefix = peekJoinPrefix(future);
    REQUIRE(futurePrefix.has_value());
    CHECK(futurePrefix->protocolVersion == 7);
    // And protocol 3's 59-byte Join, which M5 sent: the prefix says 3, so the server refuses it as another version.
    j.protocolVersion = 3;
    Bytes m5 = encoded(j);
    m5.resize(59);
    CHECK_FALSE(decode(m5, unused));
    REQUIRE(peekJoinPrefix(m5).has_value());
    CHECK(peekJoinPrefix(m5)->protocolVersion == 3);
    CHECK(futurePrefix->buildFingerprint == j.buildFingerprint);

    const Bytes eleven(join.begin(), join.begin() + 11);
    const std::optional<JoinPrefix> alone = peekJoinPrefix(eleven);
    REQUIRE(alone.has_value());
    CHECK(alone->protocolVersion == kProtocolVersion);
    CHECK(alone->buildFingerprint == 0x0A09080706050403);

    CHECK_FALSE(peekJoinPrefix(Bytes(join.begin(), join.begin() + 10)).has_value());
    Bytes hello = join;
    hello[0] = static_cast<uint8_t>(MessageType::Hello);
    CHECK_FALSE(peekJoinPrefix(hello).has_value());
    CHECK_FALSE(peekJoinPrefix({}).has_value());
}

TEST_CASE("the lobby's messages are types 8 to 13, and only they are lobby messages")
{
    int lobby = 0;
    for (int value = 0; value < 256; ++value) {
        const std::array<uint8_t, 1> packet = {static_cast<uint8_t>(value)};
        const std::optional<MessageType> type = peekType(packet);
        CHECK(type.has_value() == (value >= 1 && value <= 13));
        if (type && isLobbyMessage(*type)) {
            ++lobby;
            CHECK(value >= 8);
            CHECK(value <= 13);
        }
    }
    CHECK(lobby == 6);
    CHECK(isLobbyMessage(MessageType::Join));
    CHECK(isLobbyMessage(MessageType::ReturnToLobby));
    CHECK_FALSE(isLobbyMessage(MessageType::Hello));
    CHECK_FALSE(isLobbyMessage(MessageType::InputRelay));
}

TEST_CASE("fuzz: mutated and truncated lobby packets decode to in-range values or not at all, never a crash")
{
    const std::vector<Bytes> seeds = {
        encoded(sampleJoin()),       encoded(sampleLobby()), encoded(LobbyState{}),
        encoded(ReadyMsg{false}),    encoded(SettingsMsg{}), encoded(sampleStart()),
        encoded(ReturnToLobbyMsg{}), encoded(Welcome{}),     encoded(Reject{RejectReason::Kicked})};
    for (const Bytes& seed : seeds) {
        REQUIRE_FALSE(seed.empty());
    }
    kr::core::Rng rng(0x10BB7, 3);
    int accepted = 0, refused = 0;
    for (int i = 0; i < 20'000; ++i) {
        Bytes bytes = seeds[rng.nextBelow(static_cast<uint32_t>(seeds.size()))];
        switch (rng.nextBelow(4)) {
        case 0: // truncated
            bytes.resize(rng.nextBelow(static_cast<uint32_t>(bytes.size()) + 1));
            break;
        case 1: // a byte set to anything
            bytes[rng.nextBelow(static_cast<uint32_t>(bytes.size()))] = static_cast<uint8_t>(rng.nextU32());
            break;
        case 2: // extended
            bytes.push_back(static_cast<uint8_t>(rng.nextU32()));
            break;
        default: // bit flips, the type byte included
            for (uint32_t flips = 1 + rng.nextBelow(4); flips > 0; --flips) {
                bytes[rng.nextBelow(static_cast<uint32_t>(bytes.size()))] ^=
                    static_cast<uint8_t>(1u << rng.nextBelow(8));
            }
        }
        const int n = decodeWithEvery(bytes);
        CHECK(n <= 1); // a packet is at most one message
        (n == 0 ? refused : accepted) += 1;
        static_cast<void>(peekJoinPrefix(bytes));
    }
    CHECK(refused > 5'000);
    CHECK(accepted > 2'000);
    MESSAGE("fuzz: " << accepted << " accepted, " << refused << " refused");
}

TEST_CASE("sanitizeName keeps printable ASCII, trims the ends, cuts at 16 bytes and names the empty")
{
    CHECK(textOf(sanitizeName("alice", 0)) == "alice");
    CHECK(textOf(sanitizeName("a\tb\x7F"
                              "c\xC3\xA9",
                              0)) == "a?b?c??");
    CHECK(textOf(sanitizeName("  bob the kart  ", 0)) == "bob the kart");
    CHECK(textOf(sanitizeName("abcdefghijklmnopqrstuvwxyz", 0)) == "abcdefghijklmnop");
    CHECK(textOf(sanitizeName("   abcdefghijklmno   qrst", 0)) == "abcdefghijklmno"); // cut, then trimmed again
    CHECK(textOf(sanitizeName("", 2)) == "PLAYER 3");
    CHECK(textOf(sanitizeName("     ", 7)) == "PLAYER 8");
    CHECK(textOf(sanitizeName(std::string_view("\0\0", 2), 0)) == "??");
    const PlayerName full = sanitizeName("0123456789ABCDEF", 0);
    CHECK(std::string_view(full.data(), full.size()) == "0123456789ABCDEF"); // all 16 bytes, no NUL
    const PlayerName padded = sanitizeName("ab", 0);
    CHECK(std::all_of(padded.begin() + 2, padded.end(), [](char c) { return c == '\0'; }));
}

TEST_CASE("arena id 0 is the proving grounds, and an unknown id or name is no arena (D8)")
{
    REQUIRE_FALSE(arenaTable().empty());
    CHECK(arenaTable()[0].id == 0);
    CHECK(arenaTable()[0].name == "proving-grounds");
    for (std::size_t i = 0; i < arenaTable().size(); ++i) {
        CHECK(arenaTable()[i].id == i); // in id order, from 0, without a gap
    }
    CHECK(arenaIdForName("proving-grounds") == uint8_t{0});
    const std::optional<sim::ArenaDef> arena = arenaForId(0);
    REQUIRE(arena.has_value());
    CHECK(arena->name == sim::provingGrounds().name);
    CHECK(arena->parts.size() == sim::provingGrounds().parts.size());
    CHECK_FALSE(arenaForId(255).has_value());
    CHECK_FALSE(arenaForId(4).has_value()); // re-pin, v1.2: Lock Yard took 3, so 4 is the first id no arena has
    CHECK_FALSE(arenaIdForName("no-such-arena").has_value());
    CHECK_FALSE(arenaIdForName("").has_value());
}

TEST_CASE("arena ids 1, 2 and 3 are Lava Isle, Sky Docks and Lock Yard: the table is sim::Arenas', id for id (M6 D17, "
          "v1.2)")
{
    REQUIRE(arenaTable().size() == static_cast<std::size_t>(sim::kArenaCount));
    for (const ArenaEntry& e : arenaTable()) {
        CAPTURE(int{e.id});
        const auto id = static_cast<sim::ArenaId>(e.id);
        CHECK(e.name == sim::arenaName(id));
        CHECK(e.make().name == e.name);
        CHECK(arenaIdForName(e.name) == e.id);
        REQUIRE(arenaForId(e.id).has_value());
        CHECK(arenaForId(e.id)->name == sim::arenaDef(id).name);
    }
    const std::optional<sim::ArenaDef> lava = arenaForId(1), sky = arenaForId(2);
    REQUIRE((lava.has_value() && sky.has_value()));
    CHECK(lava->name == sim::lavaIsle().name);
    CHECK(lava->parts.size() == sim::lavaIsle().parts.size());
    CHECK(lava->lootPoints == sim::lavaIsle().lootPoints);
    CHECK(sky->name == sim::skyDocks().name);
    CHECK(sky->parts.size() == sim::skyDocks().parts.size());
    CHECK(sky->lootPoints == sim::skyDocks().lootPoints);
    CHECK(arenaIdForName("lava-isle") == uint8_t{1});
    CHECK(arenaIdForName("sky-docks") == uint8_t{2});
    CHECK(arenaIdForName("lock-yard") == uint8_t{3});
    const std::optional<sim::ArenaDef> lock = arenaForId(3);
    REQUIRE(lock.has_value());
    CHECK(lock->name == sim::lockYard().name);
    CHECK(lock->lootPoints == sim::lockYard().lootPoints);
    CHECK_FALSE(arenaIdForName("lava_isle").has_value());
}

TEST_CASE("onlineRules gives v1's rules with StartMatch's combat flag and length (I1; re-pin, M6 D16)")
{
    StartMatch start;
    start.combat = true;
    start.matchTicks = 1200;
    const sim::MatchRules rules = onlineRules(start);
    // What v1MatchRules gives a 20 s match: every field, so the server and each client roll the same 8 weapons.
    const sim::MatchRules v1 = sim::v1MatchRules(20);
    CHECK(rules.combat);
    CHECK(rules.matchTicks == 20 * sim::kTickHz);
    CHECK(rules.matchTicks == v1.matchTicks);
    CHECK(rules.respawnTicks == v1.respawnTicks);
    CHECK(rules.shieldTicks == v1.shieldTicks);
    CHECK(rules.attackCreditTicks == v1.attackCreditTicks);
    CHECK(rules.lootRespawnTicks == v1.lootRespawnTicks);
    CHECK(rules.lootPickupRadius == v1.lootPickupRadius);
    CHECK(rules.lootWeights == sim::kV1LootWeights);
    // The server's Room and every client call it on the same StartMatch: one message, one set of rules.
    std::array<uint8_t, kMaxPacketPayload> buffer{};
    StartMatch received;
    REQUIRE(decode(std::span(buffer).first(encode(start, buffer)), received));
    const sim::MatchRules client = onlineRules(received);
    CHECK(client.combat == rules.combat);
    CHECK(client.matchTicks == rules.matchTicks);
    CHECK(client.lootWeights == rules.lootWeights);
    CHECK(client.respawnTicks == rules.respawnTicks);

    start.combat = false;
    start.matchTicks = 600;
    CHECK_FALSE(onlineRules(start).combat);
    CHECK(onlineRules(start).matchTicks == 600);
}

TEST_CASE("the events digest covers the combat events in any order, and the standings digest the scores (D18)")
{
    using sim::EventKind;
    const sim::SimEvent wreck{.tick = 100, .kind = EventKind::KartWrecked, .seatA = 1, .seatB = 2, .reserved = 2};
    const sim::SimEvent loot{.tick = 120, .kind = EventKind::LootPicked, .seatA = 3, .reserved = 2, .entity = 4};
    const sim::SimEvent wreck2{.tick = 300, .kind = EventKind::KartWrecked, .seatA = 0, .reserved = 5};
    const sim::SimEvent bump{.tick = 50, .kind = EventKind::KartBump, .seatA = 0, .seatB = 1};
    const std::vector<sim::SimEvent> events = {wreck, loot, wreck2};
    const std::vector<sim::SimEvent> shuffled = {wreck2, bump, wreck, loot};

    const uint64_t digest = eventsDigest(events);
    CHECK(eventsDigest(shuffled) == digest); // the order and the non-combat events do not count
    CHECK(eventsDigest({}) != digest);
    for (int field = 0; field < 6; ++field) {
        std::vector<sim::SimEvent> changed = events;
        sim::SimEvent& e = changed[1];
        switch (field) {
        case 0:
            ++e.tick;
            break;
        case 1:
            e.kind = EventKind::KartWrecked;
            break;
        case 2:
            ++e.seatA;
            break;
        case 3:
            e.seatB = 5;
            break;
        case 4:
            ++e.reserved;
            break;
        default:
            ++e.entity;
            break;
        }
        CHECK(eventsDigest(changed) != digest);
    }

    sim::MatchState match{};
    match.seats[0] = {3, 1, 0, 0};
    match.seats[5] = {1, 4, 2, 0};
    const uint64_t standings = standingsDigest(match);
    sim::MatchState other = match;
    other.seats[5].respawnPoint = 7;
    other.lootReadyTick[2] = 999;
    CHECK(standingsDigest(other) == standings); // only the scores and deaths count
    other.seats[5].deaths = 5;
    CHECK(standingsDigest(other) != standings);
    other = match;
    other.seats[0].score = 4;
    CHECK(standingsDigest(other) != standings);
    other = match;
    std::swap(other.seats[0], other.seats[5]);
    CHECK(standingsDigest(other) != standings); // by seat
}

TEST_CASE("the server's Welcome carries its arena id, combat flag and match length")
{
    MatchConfig cfg;
    cfg.rules.combat = true;
    cfg.rules.matchTicks = 1200;
    cfg.arenaId = 0;
    kr::test::server::Rig rig(1, cfg);
    kr::test::server::FakeClient& c = rig.join();
    REQUIRE(c.welcome.has_value());
    CHECK(c.welcome->combat);
    CHECK(c.welcome->matchTicks == 1200);
    CHECK(c.welcome->arenaId == 0);

    kr::test::server::Rig plain(1); // M1's test range: what a ClientConfig{} expects
    kr::test::server::FakeClient& d = plain.join();
    REQUIRE(d.welcome.has_value());
    CHECK_FALSE(d.welcome->combat);
    CHECK(d.welcome->matchTicks == sim::MatchRules{}.matchTicks);
}
} // TEST_SUITE("net/lobby-wire")
