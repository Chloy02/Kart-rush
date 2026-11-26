// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The state codec (Task 5): the serialised bytes of a WorldState and the hash taken over them (ADR-002 rule 6). The
// quantisation tests are in QuantizationTest.cpp.
#include "sim/StateCodec.hpp"

#include "core/Hash.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/world/EntityState.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <initializer_list>
#include <span>
#include <type_traits>

using namespace kr::sim;

namespace {

using Bytes = std::array<uint8_t, kSerializedWorldBytes>;

[[nodiscard]] Bytes serialized(const WorldState& w)
{
    Bytes bytes{};
    REQUIRE(serializeWorld(w, bytes) == kSerializedWorldBytes);
    return bytes;
}

// A world in which every field of every slot that the tests mutate holds a distinct, non-zero value: seats 0 to 5 are
// active (seat 5 is the one the mutators change), and entity slots 0 to 9 are live (slot 7 is theirs).
[[nodiscard]] WorldState populatedWorld()
{
    WorldState w = emptyWorld(11);
    w.tick = 1234;
    const HandlingDef h{};
    for (int seat = 0; seat < 6; ++seat) {
        KartState& k = w.karts[static_cast<size_t>(seat)];
        placeKart(k, h, {1.5f * static_cast<float>(seat), 0.6f, -2.0f * static_cast<float>(seat)}, 0.3f * seat, 7.0f);
        k.angularVelocity = {0.1f, -0.2f, 0.3f};
        k.suspension = {0.05f, 0.06f, 0.07f, 0.08f};
        k.lastAttackTick = 100u + static_cast<uint32_t>(seat);
        k.stunTicks = 1, k.freezeTicks = 2, k.invulnTicks = 3, k.respawnTicks = 4, k.airTicks = 5;
        k.wallTicks = 6, k.landingTicks = 7, k.charge = 8, k.weaponCooldown = 9;
        k.weapon = 2, k.ammo = 3, k.surface = 1;
        k.lastAttacker = static_cast<int8_t>(seat == 0 ? -1 : 0);
    }
    w.entityCount = 10;
    for (uint32_t i = 0; i < w.entityCount; ++i) {
        EntityState& e = w.entities[i];
        e.position = {static_cast<float>(i), 1.0f, -static_cast<float>(i)};
        e.velocity = {2.0f, 0.5f, static_cast<float>(i) * 0.25f};
        e.id = static_cast<uint32_t>(makeEntityId(static_cast<uint8_t>(i % 4), 10 + i, 0).value);
        e.spawnTick = 10 + i;
        e.ticksLeft = static_cast<uint16_t>(50 + i), e.aux = static_cast<uint16_t>(i);
        e.kind = EntityKind::TestRocket;
        e.ownerSeat = static_cast<uint8_t>(i % 4), e.bounces = 1, e.flags = 2;
    }
    for (size_t i = 0; i < kMaxKarts; ++i) {
        for (size_t j = i + 1; j < kMaxKarts; ++j) {
            w.pairCooldown[i][j] = w.pairCooldown[j][i] = static_cast<uint8_t>(1 + i + j);
        }
    }
    return w;
}

// Changes the value in a way that always changes its bytes, whatever its type (a float, an enum, an integer).
template <typename T> void changeBits(T& value)
{
    static_assert(std::is_trivially_copyable_v<T>);
    auto bytes = std::bit_cast<std::array<std::byte, sizeof(T)>>(value);
    bytes[0] ^= std::byte{0x01};
    value = std::bit_cast<T>(bytes);
}

struct Mutator {
    const char* name;
    void (*apply)(WorldState&);
};

#define KR_MUTATE(field)                                                                                               \
    Mutator                                                                                                            \
    {                                                                                                                  \
        #field, [](WorldState& w) { changeBits(w.field); }                                                             \
    }

// Every field of kart 5 and of entity 7, and the world's own. A field added to a state type changes its size, which
// its static_assert rejects; it then has to be added here and to the codec.
const std::array kMutators{
    KR_MUTATE(tick),
    KR_MUTATE(entityCount),
    KR_MUTATE(rngState),
    KR_MUTATE(rngInc),
    KR_MUTATE(pairCooldown[2][6]),
    KR_MUTATE(karts[5].position.x),
    KR_MUTATE(karts[5].position.y),
    KR_MUTATE(karts[5].position.z),
    KR_MUTATE(karts[5].orientation.x),
    KR_MUTATE(karts[5].orientation.y),
    KR_MUTATE(karts[5].orientation.z),
    KR_MUTATE(karts[5].orientation.w),
    KR_MUTATE(karts[5].velocity.x),
    KR_MUTATE(karts[5].velocity.y),
    KR_MUTATE(karts[5].velocity.z),
    KR_MUTATE(karts[5].angularVelocity.x),
    KR_MUTATE(karts[5].angularVelocity.y),
    KR_MUTATE(karts[5].angularVelocity.z),
    KR_MUTATE(karts[5].suspension[0]),
    KR_MUTATE(karts[5].suspension[1]),
    KR_MUTATE(karts[5].suspension[2]),
    KR_MUTATE(karts[5].suspension[3]),
    KR_MUTATE(karts[5].lastAttackTick),
    KR_MUTATE(karts[5].boostTicks),
    KR_MUTATE(karts[5].stunTicks),
    KR_MUTATE(karts[5].freezeTicks),
    KR_MUTATE(karts[5].invulnTicks),
    KR_MUTATE(karts[5].respawnTicks),
    KR_MUTATE(karts[5].airTicks),
    KR_MUTATE(karts[5].wallTicks),
    KR_MUTATE(karts[5].landingTicks),
    KR_MUTATE(karts[5].charge),
    KR_MUTATE(karts[5].weaponCooldown),
    KR_MUTATE(karts[5].flags),
    KR_MUTATE(karts[5].health),
    KR_MUTATE(karts[5].weapon),
    KR_MUTATE(karts[5].ammo),
    KR_MUTATE(karts[5].lastAttacker),
    KR_MUTATE(karts[5].life),
    KR_MUTATE(karts[5].surface),
    KR_MUTATE(karts[5].active),
    KR_MUTATE(entities[7].position.x),
    KR_MUTATE(entities[7].position.y),
    KR_MUTATE(entities[7].position.z),
    KR_MUTATE(entities[7].velocity.x),
    KR_MUTATE(entities[7].velocity.y),
    KR_MUTATE(entities[7].velocity.z),
    KR_MUTATE(entities[7].id),
    KR_MUTATE(entities[7].spawnTick),
    KR_MUTATE(entities[7].ticksLeft),
    KR_MUTATE(entities[7].aux),
    KR_MUTATE(entities[7].kind),
    KR_MUTATE(entities[7].ownerSeat),
    KR_MUTATE(entities[7].bounces),
    KR_MUTATE(entities[7].flags),
};

#undef KR_MUTATE

// A world made of literals only, so that its serialised bytes can be written down by hand (and were checked against a
// separate implementation of the layout, in Python, when the golden value below was set).
[[nodiscard]] WorldState literalWorld()
{
    WorldState w = emptyWorld(0);
    w.rngState = 0x1122334455667788ull;
    w.rngInc = 0x99AABBCCDDEEFF01ull;
    w.tick = 0x01020304u;
    w.entityCount = 2;
    KartState& k = w.karts[1];
    k.position = {1.0f, -2.0f, 0.5f};
    k.orientation = {0.0f, 0.0f, 0.0f, 1.0f};
    k.velocity = {3.0f, 0.0f, -4.0f};
    k.angularVelocity = {0.25f, 0.125f, -0.0625f};
    k.suspension = {0.1f, 0.2f, 0.3f, 0.4f};
    k.lastAttackTick = 0xA1B2C3D4u;
    k.boostTicks = 0x0102, k.stunTicks = 0x0304, k.freezeTicks = 0x0506, k.invulnTicks = 0x0708;
    k.respawnTicks = 0x090A, k.airTicks = 0x0B0C, k.wallTicks = 0x0D0E, k.landingTicks = 0x0F10;
    k.charge = 0x1112, k.weaponCooldown = 0x1314;
    k.flags = 0x15, k.health = 0x16, k.weapon = 0x17, k.ammo = 0x18;
    k.lastAttacker = -2;
    k.life = LifeState::Wrecked;
    k.surface = 0x1A, k.active = 1;
    EntityState& e = w.entities[1];
    e.position = {-1.5f, 2.5f, 100.0f};
    e.velocity = {0.0f, 8.0f, -16.0f};
    e.id = 0x03ABCDEFu, e.spawnTick = 0xDEADBEEFu;
    e.ticksLeft = 0x2122, e.aux = 0x2324;
    e.kind = EntityKind::TestMine;
    e.ownerSeat = 3, e.bounces = 0x26, e.flags = 0x27;
    w.pairCooldown[1][6] = 9;
    w.pairCooldown[6][1] = 9;
    return w;
}

} // namespace

TEST_SUITE("sim/state") {
TEST_CASE("serializeWorld writes exactly kSerializedWorldBytes, and the hash of those bytes is hashWorld")
{
    static_assert(kSerializedWorldBytes == 3544); // M3: 3,448 + the 96-byte match block (D2)
    const WorldState w = populatedWorld();
    Bytes bytes{};
    bytes.fill(0xAA);
    CHECK(serializeWorld(w, bytes) == 3544); // M3: 3,448 + the 96-byte match block (D2)
    CHECK(hashWorld(w) == kr::core::fnv1a64(std::as_bytes(std::span{bytes})));
}

TEST_CASE("every field reaches the hash")
{
    const WorldState base = populatedWorld();
    const uint64_t baseHash = hashWorld(base);
    const Bytes baseBytes = serialized(base);
    for (const Mutator& m : kMutators) {
        INFO("field " << m.name);
        WorldState changed = base;
        m.apply(changed);
        CHECK(hashWorld(changed) != baseHash);
        CHECK(serialized(changed) != baseBytes);
    }
}

TEST_CASE("every byte of a WorldState reaches the hash")
{
    // The list above names the fields this task knew of. This sweep needs no list: the state types have no padding, so
    // each byte of the struct belongs to a field, and changing any one of them has to change the hash. It would catch
    // a field that the codec forgot even if the mutators did too.
    static_assert(std::is_trivially_copyable_v<WorldState>);
    const WorldState base = populatedWorld();
    const uint64_t baseHash = hashWorld(base);
    for (size_t offset = 0; offset < sizeof(WorldState); ++offset) {
        WorldState changed = base;
        reinterpret_cast<std::byte*>(&changed)[offset] ^= std::byte{0x01};
        if (hashWorld(changed) == baseHash) {
            FAIL("byte " << offset << " of WorldState does not reach the hash");
        }
    }
}

TEST_CASE("the serialised form is little-endian, field by field, in the documented layout")
{
    const WorldState w = literalWorld();
    const Bytes b = serialized(w);
    // Checks the bytes from `offset` on against the list, naming the offset of the first one that differs.
    const auto at = [&b](size_t offset, std::initializer_list<uint8_t> expected) {
        size_t i = offset;
        for (const uint8_t byte : expected) {
            INFO("offset " << i);
            CHECK(b[i] == byte);
            ++i;
        }
    };
    // The world's own fields: tick, entityCount, rngState, rngInc (24 bytes).
    at(0, {0x04, 0x03, 0x02, 0x01});
    at(4, {0x02, 0x00, 0x00, 0x00});
    at(8, {0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11});
    at(16, {0x01, 0xFF, 0xEE, 0xDD, 0xCC, 0xBB, 0xAA, 0x99});
    // Kart 1 starts at 24 + 100 and is laid out in the struct's order.
    const size_t kart = 24 + 100;
    at(kart + 0, {0x00, 0x00, 0x80, 0x3F});  // position.x = 1.0f
    at(kart + 4, {0x00, 0x00, 0x00, 0xC0});  // position.y = -2.0f
    at(kart + 24, {0x00, 0x00, 0x80, 0x3F}); // orientation.w = 1.0f
    at(kart + 28, {0x00, 0x00, 0x40, 0x40}); // velocity.x = 3.0f
    at(kart + 48, {0x00, 0x00, 0x80, 0xBD}); // angularVelocity.z = -0.0625f
    at(kart + 52, {0xCD, 0xCC, 0xCC, 0x3D}); // suspension[0] = 0.1f
    at(kart + 68, {0xD4, 0xC3, 0xB2, 0xA1}); // lastAttackTick
    at(kart + 72, {0x02, 0x01, 0x04, 0x03}); // boostTicks, stunTicks
    at(kart + 86, {0x10, 0x0F});             // landingTicks
    at(kart + 88, {0x12, 0x11, 0x14, 0x13}); // charge, weaponCooldown
    at(kart + 92, {0x15, 0x16, 0x17, 0x18}); // flags, health, weapon, ammo
    at(kart + 96, {0xFE, 0x01, 0x1A, 0x01}); // lastAttacker = -2, life = Wrecked, surface, active
    // Entity 1 starts at 24 + 800 + 40.
    const size_t entity = 24 + 800 + 40;
    at(entity + 0, {0x00, 0x00, 0xC0, 0xBF});  // position.x = -1.5f
    at(entity + 8, {0x00, 0x00, 0xC8, 0x42});  // position.z = 100.0f
    at(entity + 20, {0x00, 0x00, 0x80, 0xC1}); // velocity.z = -16.0f
    at(entity + 24, {0xEF, 0xCD, 0xAB, 0x03}); // id
    at(entity + 28, {0xEF, 0xBE, 0xAD, 0xDE}); // spawnTick
    at(entity + 32, {0x22, 0x21, 0x24, 0x23}); // ticksLeft, aux
    at(entity + 36, {0x03, 0x03, 0x26, 0x27}); // kind = TestMine, ownerSeat, bounces, flags
    // The cooldown matrix: 64 bytes, row-major, both halves. M3: the 96-byte match block follows it (D2).
    const size_t pairs = 24 + 800 + 2560;
    CHECK(pairs + 64 + 96 == kSerializedWorldBytes);
    CHECK(b[pairs + 1 * 8 + 6] == 9);
    CHECK(b[pairs + 6 * 8 + 1] == 9);
    CHECK(b[pairs + 1 * 8 + 5] == 0);
    // Everything the literal world leaves empty is zero: the first kart, and the tail of the entity table.
    CHECK(std::all_of(b.begin() + 24, b.begin() + 24 + 100, [](uint8_t v) { return v == 0; }));
    CHECK(std::all_of(b.begin() + 24 + 800 + 2 * 40, b.begin() + pairs, [](uint8_t v) { return v == 0; }));
}

TEST_CASE("the hash of a literal world is pinned: the layout and the hash are the same on every platform")
{
    // FNV-1a over the 3,448 bytes that a separate Python implementation of the layout produced for this world. Integers
    // and float literals (whose bits IEEE 754 fixes) only, so it is the same on every platform: a hard gate under Wine.
    // M3: those bytes are now the prefix before the match block (D2), which the literal world leaves zero.
    const Bytes b = serialized(literalWorld());
    CHECK(kr::core::fnv1a64(std::as_bytes(std::span{b}.first<3448>())) == 0xcf7dca1899173c3cull);
    CHECK(std::all_of(b.begin() + 3448, b.end(), [](uint8_t v) { return v == 0; }));
}

TEST_CASE("hashKart hashes the kart's bytes as serializeWorld lays them out")
{
    const WorldState w = populatedWorld();
    const Bytes b = serialized(w);
    for (size_t seat = 0; seat < kMaxKarts; ++seat) {
        INFO("seat " << seat);
        const auto slice = std::as_bytes(std::span{b}.subspan(24 + 100 * seat, 100));
        CHECK(hashKart(w.karts[seat]) == kr::core::fnv1a64(slice));
    }
    CHECK(hashKart(w.karts[0]) != hashKart(w.karts[1]));
    // An inactive kart is 100 zero bytes, which is what every empty slot hashes as.
    const std::array<std::byte, 100> zeros{};
    CHECK(hashKart(w.karts[7]) == kr::core::fnv1a64(std::span<const std::byte>{zeros}));
}

TEST_CASE("equal worlds serialise to equal bytes and hash alike; a copy is equal")
{
    const WorldState a = populatedWorld();
    const WorldState b = populatedWorld();
    CHECK(serialized(a) == serialized(b));
    CHECK(hashWorld(a) == hashWorld(b));
    const WorldState copy = a;
    CHECK(hashWorld(copy) == hashWorld(a));
}
} // TEST_SUITE("sim/state")
