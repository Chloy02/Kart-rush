// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Quantisation (Task 5): the world as snapshot integers. The codec's tests are in StateCodecTest.cpp.
#include "sim/Quantization.hpp"

#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"
#include "core/Quat.hpp"
#include "core/Rng.hpp"
#include "sim/SimTypes.hpp"
#include "sim/StateCodec.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/world/EntityState.hpp"
#include "support/MathTestSupport.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <initializer_list>
#include <limits>
#include <span>
#include <string>
#include <type_traits>
#include <vector>
#include <xmmintrin.h>

using namespace kr::sim;
using kr::core::kPi;
using kr::core::Quat;
using kr::core::Vec3;
using kr::test::bitsOf;

namespace {

using Bytes = std::array<uint8_t, kSerializedWorldBytes>;

[[nodiscard]] Bytes serialized(const WorldState& w)
{
    Bytes bytes{};
    REQUIRE(serializeWorld(w, bytes) == kSerializedWorldBytes);
    return bytes;
}

template <typename T> [[nodiscard]] bool allZeroBytes(const T& value)
{
    static_assert(std::is_trivially_copyable_v<T>);
    const auto bytes = std::as_bytes(std::span<const T, 1>{&value, 1});
    return std::ranges::all_of(bytes, [](std::byte b) { return b == std::byte{0}; });
}

// The simulation's own generator, seeded, so that every run (and every platform) sees the same states.
class Gen {
  public:
    explicit Gen(uint64_t seed) : rng_(seed, 0x7E57) {}
    [[nodiscard]] float uniform(float lo, float hi) { return lo + (hi - lo) * rng_.nextFloat01(); }
    [[nodiscard]] uint32_t u32() { return rng_.nextU32(); }
    [[nodiscard]] uint64_t u64() { return (uint64_t{rng_.nextU32()} << 32) | rng_.nextU32(); }
    [[nodiscard]] uint16_t u16() { return static_cast<uint16_t>(rng_.nextU32()); }
    [[nodiscard]] uint8_t u8() { return static_cast<uint8_t>(rng_.nextU32()); }
    [[nodiscard]] uint32_t below(uint32_t bound) { return rng_.nextBelow(bound); }
    [[nodiscard]] Vec3 vec(float range)
    {
        return {uniform(-range, range), uniform(-range, range), uniform(-range, range)};
    }

    // Uniform on the unit 3-sphere: a point of the 4-ball, rejected when it is too short to normalise well, scaled out.
    [[nodiscard]] Quat unitQuat()
    {
        for (;;) {
            const Quat q{uniform(-1.0f, 1.0f), uniform(-1.0f, 1.0f), uniform(-1.0f, 1.0f), uniform(-1.0f, 1.0f)};
            const float lengthSquared = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
            if (lengthSquared <= 1.0f && lengthSquared >= 0.01f) {
                return kr::core::normalized(q);
            }
        }
    }

  private:
    kr::core::Rng rng_;
};

constexpr float kPositionRange = 1500.0f; // m: the wire's +-1024 m with room to spare
constexpr float kKartVelocityRange = 60.0f;
constexpr float kAngularVelocityRange = 30.0f;
constexpr float kEntityVelocityRange = 120.0f;

// A random active kart: every float inside its code's range, every integer a full-range random value.
[[nodiscard]] KartState randomKart(Gen& g)
{
    KartState k;
    clearKart(k);
    k.position = g.vec(kPositionRange);
    k.orientation = g.unitQuat();
    k.velocity = g.vec(kKartVelocityRange);
    k.angularVelocity = g.vec(kAngularVelocityRange);
    for (float& s : k.suspension) {
        s = g.uniform(0.0f, 0.5f);
    }
    k.lastAttackTick = g.u32();
    k.boostTicks = g.u16(), k.stunTicks = g.u16(), k.freezeTicks = g.u16(), k.invulnTicks = g.u16();
    k.respawnTicks = g.u16(), k.airTicks = g.u16(), k.wallTicks = g.u16(), k.landingTicks = g.u16();
    k.charge = g.u16(), k.weaponCooldown = g.u16();
    k.flags = g.u8(), k.health = g.u8(), k.weapon = g.u8(), k.ammo = g.u8();
    k.lastAttacker = static_cast<int8_t>(g.u8());
    k.life = static_cast<LifeState>(g.below(2));
    k.surface = g.u8();
    k.active = 1;
    return k;
}

[[nodiscard]] EntityState randomEntity(Gen& g)
{
    EntityState e;
    e.position = g.vec(kPositionRange);
    e.velocity = g.vec(kEntityVelocityRange);
    e.id = g.u32(), e.spawnTick = g.u32();
    e.ticksLeft = g.u16(), e.aux = g.u16();
    e.kind = static_cast<EntityKind>(1 + g.below(4));
    e.ownerSeat = g.u8(), e.bounces = g.u8(), e.flags = g.u8();
    return e;
}

// A canonical world: inactive karts and the slots from entityCount on are all-zero, the cooldown matrix is symmetric.
[[nodiscard]] WorldState randomWorld(Gen& g)
{
    WorldState w = emptyWorld(g.u64());
    w.tick = g.u32();
    w.rngState = g.u64();
    w.rngInc = g.u64() | 1u;
    for (KartState& k : w.karts) {
        if (g.below(4) != 0) {
            k = randomKart(g);
        }
    }
    w.entityCount = g.below(kMaxEntities + 1);
    for (uint32_t i = 0; i < w.entityCount; ++i) {
        w.entities[i] = randomEntity(g);
    }
    for (size_t i = 0; i < kMaxKarts; ++i) {
        for (size_t j = i + 1; j < kMaxKarts; ++j) {
            w.pairCooldown[i][j] = w.pairCooldown[j][i] = g.u8();
        }
    }
    return w;
}

// The world of the "zero forms" case: 3 placed karts and hand-filled, id-sorted entity slots 0 to 4, which is what a
// snapshot of a live match holds. Built twice to prove that equal worlds serialise to equal bytes.
[[nodiscard]] WorldState threeKartsFiveEntities()
{
    WorldState w = emptyWorld(3);
    const HandlingDef h{};
    for (int seat = 0; seat < 3; ++seat) {
        placeKart(w.karts[static_cast<size_t>(seat)], h, {4.0f * static_cast<float>(seat), 0.6f, -3.0f}, 0.25f * seat,
                  9.0f);
    }
    w.entityCount = 5;
    for (uint32_t i = 0; i < w.entityCount; ++i) {
        EntityState& e = w.entities[i];
        e.position = {1.0f + static_cast<float>(i), 1.0f, 2.0f};
        e.velocity = {20.0f, 0.0f, -5.0f * static_cast<float>(i)};
        e.id = makeEntityId(static_cast<uint8_t>(i / 2), 40, static_cast<uint8_t>(i % 2)).value;
        e.spawnTick = 40;
        e.ticksLeft = static_cast<uint16_t>(100 - i);
        e.kind = EntityKind::TestRocket;
        e.ownerSeat = static_cast<uint8_t>(i / 2);
    }
    w.pairCooldown[0][2] = w.pairCooldown[2][0] = 12;
    return w;
}

// What a thread starts with, and the bits that are settings rather than sticky flags (as in FpEnvTest).
constexpr uint32_t kControlBits = 0xFFC0;

class MxcsrRestorer {
  public:
    MxcsrRestorer() : saved_(_mm_getcsr()) {}
    ~MxcsrRestorer() { _mm_setcsr(saved_); }
    MxcsrRestorer(const MxcsrRestorer&) = delete;
    MxcsrRestorer& operator=(const MxcsrRestorer&) = delete;

  private:
    unsigned int saved_;
};

// An MXCSR value as hex text, "0x5F80". doctest's INFO stream does not apply std::hex, so a plain number would print in
// decimal ("{?}24448") in a failure report, where the hex is what anyone comparing it with the manual looks for.
[[nodiscard]] std::string mxcsrText(uint32_t csr)
{
    static constexpr char kDigits[] = "0123456789ABCDEF";
    std::string text = "0x0000";
    for (size_t i = text.size(); i > 2; --i, csr >>= 4u) {
        text[i - 1] = kDigits[csr & 0xFu];
    }
    return text;
}

[[nodiscard]] double distance(float a, float b)
{
    return std::abs(static_cast<double>(a) - static_cast<double>(b));
}

// The worst error over many states, and whether every exact field was exact.
struct RoundTripStats {
    double position = 0, kartVelocity = 0, angularVelocity = 0, suspension = 0, entityVelocity = 0;
    bool integersExact = true, zeroFormsExact = true;
    size_t firstBadState = 0;
};

[[nodiscard]] bool sameKartIntegers(const KartState& a, const KartState& b)
{
    return a.lastAttackTick == b.lastAttackTick && a.boostTicks == b.boostTicks && a.stunTicks == b.stunTicks &&
           a.freezeTicks == b.freezeTicks && a.invulnTicks == b.invulnTicks && a.respawnTicks == b.respawnTicks &&
           a.airTicks == b.airTicks && a.wallTicks == b.wallTicks && a.landingTicks == b.landingTicks &&
           a.charge == b.charge && a.weaponCooldown == b.weaponCooldown && a.flags == b.flags && a.health == b.health &&
           a.weapon == b.weapon && a.ammo == b.ammo && a.lastAttacker == b.lastAttacker && a.life == b.life &&
           a.surface == b.surface && a.active == b.active;
}

[[nodiscard]] bool sameEntityIntegers(const EntityState& a, const EntityState& b)
{
    return a.id == b.id && a.spawnTick == b.spawnTick && a.ticksLeft == b.ticksLeft && a.aux == b.aux &&
           a.kind == b.kind && a.ownerSeat == b.ownerSeat && a.bounces == b.bounces && a.flags == b.flags;
}

// The largest component difference of two vectors, folded into `slot`.
void worstOf(double& slot, Vec3 a, Vec3 b)
{
    slot = std::max({slot, distance(a.x, b.x), distance(a.y, b.y), distance(a.z, b.z)});
}

void accumulate(RoundTripStats& stats, size_t index, const WorldState& w, const WorldState& d)
{
    bool exact = w.tick == d.tick && w.entityCount == d.entityCount && w.rngState == d.rngState &&
                 w.rngInc == d.rngInc && w.pairCooldown == d.pairCooldown;
    bool zeroForms = true;
    for (size_t i = 0; i < kMaxKarts; ++i) {
        const KartState& a = w.karts[i];
        const KartState& b = d.karts[i];
        if (a.active == 0) {
            zeroForms = zeroForms && allZeroBytes(b);
            continue;
        }
        exact = exact && sameKartIntegers(a, b);
        worstOf(stats.position, a.position, b.position);
        worstOf(stats.kartVelocity, a.velocity, b.velocity);
        worstOf(stats.angularVelocity, a.angularVelocity, b.angularVelocity);
        for (size_t s = 0; s < a.suspension.size(); ++s) {
            stats.suspension = std::max(stats.suspension, distance(a.suspension[s], b.suspension[s]));
        }
    }
    for (size_t i = 0; i < kMaxEntities; ++i) {
        const EntityState& a = w.entities[i];
        const EntityState& b = d.entities[i];
        if (i >= w.entityCount) {
            zeroForms = zeroForms && allZeroBytes(b);
            continue;
        }
        exact = exact && sameEntityIntegers(a, b);
        worstOf(stats.position, a.position, b.position);
        worstOf(stats.entityVelocity, a.velocity, b.velocity);
    }
    if ((!exact || !zeroForms) && stats.integersExact && stats.zeroFormsExact) {
        stats.firstBadState = index;
    }
    stats.integersExact = stats.integersExact && exact;
    stats.zeroFormsExact = stats.zeroFormsExact && zeroForms;
}

// The largest per-component difference between two quaternions, taking q and -q as the same rotation.
[[nodiscard]] double quatError(Quat a, Quat b)
{
    const double direct = std::max({distance(a.x, b.x), distance(a.y, b.y), distance(a.z, b.z), distance(a.w, b.w)});
    const double flipped =
        std::max({distance(a.x, -b.x), distance(a.y, -b.y), distance(a.z, -b.z), distance(a.w, -b.w)});
    return std::min(direct, flipped);
}

[[nodiscard]] WorldState poisoned()
{
    WorldState w;
    std::memset(static_cast<void*>(&w), 0xCD, sizeof w);
    return w;
}

[[nodiscard]] WorldState zeroed()
{
    WorldState w;
    std::memset(static_cast<void*>(&w), 0, sizeof w);
    return w;
}

// A world with one active kart (seat 0) that holds the given position, velocity and suspension.
[[nodiscard]] WorldState oneKart(Vec3 position, Vec3 velocity, float suspension)
{
    WorldState w = emptyWorld(1);
    placeKart(w.karts[0], HandlingDef{}, {}, 0.0f, 0.0f);
    w.karts[0].position = position;
    w.karts[0].velocity = velocity;
    w.karts[0].suspension.fill(suspension);
    return w;
}

} // namespace

TEST_SUITE("sim/state") {
TEST_CASE("dequantize writes every byte of its output, zero forms included")
{
    Gen g(5150);
    for (int n = 0; n < 40; ++n) {
        INFO("world " << n);
        const WorldState source = n == 0 ? emptyWorld(9) : randomWorld(g);
        const QuantizedWorld q = quantize(source);
        WorldState fromPoison = poisoned();
        WorldState fromZero = zeroed();
        dequantize(q, fromPoison);
        dequantize(q, fromZero);
        CHECK(serialized(fromPoison) == serialized(fromZero));
        CHECK(hashWorld(fromPoison) == hashWorld(fromZero));
    }
}

TEST_CASE("an empty world, an inactive kart and a slot at or beyond entityCount quantise to all-zero")
{
    // The all-zero forms are canonical (WorldState.hpp): quantize drops whatever junk an empty slot holds, and
    // dequantize makes the bytes zero, not the identity quaternion that a default-constructed kart would have.
    const WorldState empty = emptyWorld(77);
    QuantizedWorld expected{};
    expected.rngState = empty.rngState;
    expected.rngInc = empty.rngInc;
    CHECK(quantize(empty) == expected);

    WorldState dirty = threeKartsFiveEntities();
    std::memset(static_cast<void*>(&dirty.karts[6]), 0x5A, sizeof(KartState)); // active = 0x5A: a live-looking slot
    dirty.karts[6].active = 0;
    Gen g(1);
    dirty.entities[9] = randomEntity(g); // beyond entityCount (5): junk that must not survive
    const QuantizedWorld q = quantize(dirty);
    CHECK(q.karts[6] == QuantizedKart{});
    CHECK(q.entities[9] == QuantizedEntity{});
    WorldState back = poisoned();
    dequantize(q, back);
    CHECK(allZeroBytes(back.karts[6]));
    CHECK(allZeroBytes(back.entities[9]));

    // And an inactive kart slot (or an entity slot past the count) that a snapshot's integers fill with junk still
    // becomes zero bytes.
    QuantizedWorld junk = q;
    junk.karts[7].position = {5, 6, 7};
    junk.karts[7].health = 99;
    junk.entities[20].id = 0xFFFFFFFF;
    junk.entities[20].position = {1, 2, 3};
    back = poisoned();
    dequantize(junk, back);
    CHECK(allZeroBytes(back.karts[7]));
    CHECK(allZeroBytes(back.entities[20]));
}

TEST_CASE("zero forms survive a round trip, and equal worlds serialise to equal bytes")
{
    WorldState w = threeKartsFiveEntities();
    applyQuantization(w);
    for (size_t seat = 3; seat < kMaxKarts; ++seat) {
        INFO("kart " << seat);
        CHECK(allZeroBytes(w.karts[seat]));
    }
    for (size_t slot = 5; slot < kMaxEntities; ++slot) {
        INFO("entity slot " << slot);
        CHECK(allZeroBytes(w.entities[slot]));
    }
    // And the slots that are live did not collapse into zero forms.
    for (size_t seat = 0; seat < 3; ++seat) {
        CHECK(w.karts[seat].active == 1);
        CHECK(w.karts[seat].health == kMaxHealth);
    }
    for (size_t slot = 0; slot < 5; ++slot) {
        CHECK(w.entities[slot].kind == EntityKind::TestRocket);
    }
    CHECK(w.entityCount == 5);

    WorldState second = threeKartsFiveEntities();
    applyQuantization(second);
    CHECK(serialized(w) == serialized(second));
    CHECK(hashWorld(w) == hashWorld(second));

    // applyQuantization is dequantize(quantize(w)), as ADR-004 says both sides do.
    WorldState viaParts = zeroed();
    dequantize(quantize(threeKartsFiveEntities()), viaParts);
    CHECK(serialized(viaParts) == serialized(w));
}

TEST_CASE("the match block is integers, carried verbatim: quantise, dequantise and applyQuantization keep it (M3 D2)")
{
    WorldState w = threeKartsFiveEntities();
    w.match.seats[0] = {7, 3, 5, 0};
    w.match.seats[7] = {255, 254, 7, 9}; // any byte, the reserved one too
    w.match.lootReadyTick[0] = 1;
    w.match.lootReadyTick[11] = 0xFFFFFFFFu;
    w.match.lootReadyTick[15] = 0x12345678u;
    const QuantizedWorld q = quantize(w);
    CHECK(q.match == w.match);
    WorldState back = zeroed();
    dequantize(q, back);
    CHECK(back.match == w.match);
    WorldState applied = w;
    applyQuantization(applied);
    CHECK(applied.match == w.match);
}

TEST_CASE("round trips stay within the quantisation steps over 10,000 seeded random states")
{
    Gen g(20261104);
    RoundTripStats stats;
    size_t reQuantisedDiffers = 0;
    for (size_t n = 0; n < 10000; ++n) {
        const WorldState w = randomWorld(g);
        const QuantizedWorld q = quantize(w);
        WorldState d = poisoned();
        dequantize(q, d);
        accumulate(stats, n, w, d);

        // Everything but the rotation re-quantises to the same code: the dequantised value is code / scale, exactly.
        QuantizedWorld again = quantize(d);
        for (size_t seat = 0; seat < kMaxKarts; ++seat) {
            again.karts[seat].orientation = q.karts[seat].orientation;
        }
        reQuantisedDiffers += again == q ? 0 : 1;
    }
    INFO("first state with an inexact integer or a dirty zero form: " << stats.firstBadState);
    CHECK(stats.position <= 1.0 / 2048);
    CHECK(stats.kartVelocity <= 1.0 / 1024);
    CHECK(stats.angularVelocity <= 1.0 / 1024);
    CHECK(stats.suspension <= 1.0 / 8192);
    CHECK(stats.entityVelocity <= 1.0 / 512);
    CHECK(stats.integersExact);
    CHECK(stats.zeroFormsExact);
    CHECK(reQuantisedDiffers == 0);
    // The bounds are not vacuous: the worst errors come close to half a step.
    CHECK(stats.position > 0.9 / 2048);
    CHECK(stats.entityVelocity > 0.9 / 512);
}

TEST_CASE("positions round half up, as floor(x + 0.5), and never by a float addition's rounding")
{
    const auto positionCode = [](float x) { return quantize(oneKart({x, 0, 0}, {}, 0)).karts[0].position[0]; };
    CHECK(positionCode(0.0f) == 0);
    CHECK(positionCode(0.5f / 1024) == 1);
    CHECK(positionCode(-0.5f / 1024) == 0);
    CHECK(positionCode(1.5f / 1024) == 2);
    CHECK(positionCode(-1.5f / 1024) == -1);
    CHECK(positionCode(-1.0f) == -1024);
    CHECK(positionCode(1023.25f) == 1047808);
    // The float just below half a step is not a half: floor(x + 0.5f) in float arithmetic would round the sum up to 1.
    const float justBelowHalf = std::bit_cast<float>(0x3EFFFFFFu) / 1024.0f; // 0.49999997 of a step
    CHECK(positionCode(justBelowHalf) == 0);
    CHECK(positionCode(-justBelowHalf) == 0);
    // The decoded value is exact: code / 1024.
    WorldState w = oneKart({3.0f / 1024, 0, 0}, {}, 0);
    applyQuantization(w);
    CHECK(w.karts[0].position.x == 3.0f / 1024);
}

TEST_CASE("kart velocity beyond +-64 m/s and entity velocity beyond +-128 m/s saturate and never wrap")
{
    const auto velocityCode = [](float v) { return quantize(oneKart({}, {v, 0, 0}, 0)).karts[0].velocity[0]; };
    CHECK(velocityCode(63.0f) == 32256);
    CHECK(velocityCode(-63.0f) == -32256);
    CHECK(velocityCode(63.998f) == 32767);
    CHECK(velocityCode(64.0f) == 32767);
    CHECK(velocityCode(70.0f) == 32767);
    CHECK(velocityCode(-70.0f) == -32767);
    CHECK(velocityCode(1.0e9f) == 32767);
    CHECK(velocityCode(-1.0e30f) == -32767);
    CHECK(velocityCode(std::numeric_limits<float>::max()) == 32767);
    CHECK(velocityCode(kr::test::kInf) == 32767);
    CHECK(velocityCode(-kr::test::kInf) == -32767);
    // 65 m/s must not come back as -63 m/s, or 1 m/s: a wrap would.
    WorldState fast = oneKart({}, {65.0f, -65.0f, 200.0f}, 0);
    applyQuantization(fast);
    CHECK(fast.karts[0].velocity.x == 32767.0f / 512);
    CHECK(fast.karts[0].velocity.y == -32767.0f / 512);
    CHECK(fast.karts[0].velocity.z == 32767.0f / 512);

    const auto entityCode = [](float v) {
        WorldState w = emptyWorld(1);
        w.entityCount = 1;
        w.entities[0].kind = EntityKind::TestRocket;
        w.entities[0].velocity = {v, 0, 0};
        return quantize(w).entities[0].velocity[0];
    };
    CHECK(entityCode(127.0f) == 32512);
    CHECK(entityCode(-127.0f) == -32512);
    CHECK(entityCode(128.0f) == 32767); // would be 32768: one past int16's maximum
    CHECK(entityCode(-128.0f) == -32767);
    CHECK(entityCode(500.0f) == 32767);
    CHECK(entityCode(-1.0e30f) == -32767);
    CHECK(entityCode(kr::test::kInf) == 32767);
    // 92 m/s, the fastest a rocket launches (a kart at 25 m/s plus the muzzle speed), is in range at 1/256.
    CHECK(entityCode(92.0f) == 92 * 256);
}

TEST_CASE("positions and suspensions saturate too, and a NaN becomes code zero")
{
    const WorldState far = oneKart({1.0e30f, -1.0e30f, kr::test::kInf}, {}, 1000.0f);
    QuantizedWorld q = quantize(far);
    CHECK(q.karts[0].position[0] == std::numeric_limits<int32_t>::max());
    CHECK(q.karts[0].position[1] == std::numeric_limits<int32_t>::min());
    CHECK(q.karts[0].position[2] == std::numeric_limits<int32_t>::max());
    CHECK(q.karts[0].suspension == std::array<uint16_t, 4>{65535, 65535, 65535, 65535});
    const WorldState negative = oneKart({-kr::test::kInf, 0, 0}, {}, -1.0f);
    q = quantize(negative);
    CHECK(q.karts[0].position[0] == std::numeric_limits<int32_t>::min());
    CHECK(q.karts[0].suspension == std::array<uint16_t, 4>{0, 0, 0, 0});

    // Corrupt state must quantise the same on every peer, and without undefined behaviour (the sanitizer build turns
    // an out-of-range float-to-int conversion into an error).
    WorldState nan = oneKart({kr::test::kNaN, 1.0f, 2.0f}, {kr::test::kNaN, 0, 0}, kr::test::kNaN);
    nan.karts[0].angularVelocity = {kr::test::kNaN, kr::test::kInf, -kr::test::kInf};
    nan.karts[0].orientation = {kr::test::kNaN, kr::test::kNaN, kr::test::kNaN, kr::test::kNaN};
    q = quantize(nan);
    CHECK(q.karts[0].position == std::array<int32_t, 3>{0, 1024, 2048});
    CHECK(q.karts[0].velocity == std::array<int16_t, 3>{0, 0, 0});
    CHECK(q.karts[0].angularVelocity == std::array<int16_t, 3>{0, 32767, -32767});
    CHECK(q.karts[0].suspension == std::array<uint16_t, 4>{0, 0, 0, 0});
    WorldState back = poisoned();
    dequantize(q, back);
    const Quat r = back.karts[0].orientation;
    CHECK(std::isfinite(r.x + r.y + r.z + r.w));
}

TEST_CASE("packQuat: q and -q pack identically, and the error is within 1.5e-3 per component")
{
    Gen g(31337);
    double worst = 0;
    size_t signMismatches = 0;
    for (int n = 0; n < 10000; ++n) {
        const Quat q = g.unitQuat();
        const uint32_t packed = packQuat(q);
        signMismatches += packed == packQuat(Quat{-q.x, -q.y, -q.z, -q.w}) ? 0 : 1;
        const Quat back = unpackQuat(packed);
        worst = std::max(worst, quatError(back, q));
        // The unpacked rotation is a unit quaternion, whichever component was dropped.
        REQUIRE(std::abs(back.x * back.x + back.y * back.y + back.z * back.z + back.w * back.w - 1.0f) < 1e-5f);
    }
    CHECK(signMismatches == 0);
    CHECK(worst <= 1.5e-3);
    CHECK(worst > 5e-4); // 10 bits over 1.41 is a step of 1.4e-3: the check is not vacuous
}

TEST_CASE("packQuat: the structure of the code, and the first component wins a tie")
{
    // Index 3 (w) is the largest component of the identity: the top two bits are 3.
    CHECK((packQuat(Quat{0.0f, 0.0f, 0.0f, 1.0f}) >> 30) == 3);
    CHECK((packQuat(Quat{0.0f, 0.0f, 0.0f, -1.0f}) >> 30) == 3);
    CHECK((packQuat(Quat{1.0f, 0.0f, 0.0f, 0.0f}) >> 30) == 0);
    CHECK((packQuat(Quat{0.0f, 1.0f, 0.0f, 0.0f}) >> 30) == 1);
    CHECK((packQuat(Quat{0.0f, 0.0f, 1.0f, 0.0f}) >> 30) == 2);
    // Equal sizes: the lowest index is the one that is dropped.
    const float h = 0.5f;
    CHECK((packQuat(Quat{h, h, h, h}) >> 30) == 0);
    CHECK((packQuat(Quat{h, h, h, h}) == packQuat(Quat{-h, -h, -h, -h})));
    // The three that remain are 10 bits each; the identity's three zeros all sit at the middle of the code range.
    const uint32_t identity = packQuat(Quat{});
    CHECK((identity & 0x3FFFFFFFu) == ((512u << 20) | (512u << 10) | 512u));
    // A zero, NaN or infinite quaternion packs to something that unpacks to a unit quaternion, not to NaN.
    for (const Quat bad : {Quat{0, 0, 0, 0}, Quat{kr::test::kNaN, 0, 0, 1}, Quat{kr::test::kInf, 0, 0, 0},
                           Quat{1e30f, -1e30f, 1e30f, 1e30f}}) {
        const Quat back = unpackQuat(packQuat(bad));
        CHECK(std::isfinite(back.x + back.y + back.z + back.w));
    }
    // Any 32-bit code unpacks to a finite quaternion, so a hostile snapshot cannot inject a NaN.
    Gen g(404);
    for (int n = 0; n < 2000; ++n) {
        const Quat back = unpackQuat(g.u32());
        REQUIRE(std::isfinite(back.x + back.y + back.z + back.w));
    }
}

TEST_CASE("re-quantising a dequantised yaw-90 degree kart changes its code")
{
    // The hazard behind the "quantise once" rule. At yaw +-90 degrees a kart's y and w are the same size, so which of
    // the two is dropped depends on the last bit, and decoding moves the last bit. Tasks 16 and 21 enforce the rule;
    // this pins what it is for.
    for (const float yaw : {kPi / 2, -kPi / 2}) {
        INFO("yaw " << yaw);
        WorldState w = emptyWorld(1);
        placeKart(w.karts[0], HandlingDef{}, {0.0f, 0.6f, 0.0f}, yaw, 0.0f);
        const QuantizedWorld first = quantize(w);
        WorldState restored = poisoned();
        dequantize(first, restored);
        const QuantizedWorld second = quantize(restored);
        CHECK(second.karts[0].orientation != first.karts[0].orientation);
        // At world level: applying the quantisation a second time changes the state.
        WorldState once = w;
        applyQuantization(once);
        WorldState twice = once;
        applyQuantization(twice);
        CHECK(hashWorld(once) != hashWorld(twice));
    }
}

TEST_CASE("quantisation ignores the caller's MXCSR")
{
    Gen g(808);
    std::array<WorldState, 25> worlds{};
    std::array<QuantizedWorld, 25> reference{};
    std::array<Bytes, 25> restored{};
    std::array<uint32_t, 2000> codes{};
    std::array<uint32_t, 2000> codeBits{};
    std::array<Quat, 2000> quats{};
    std::array<uint32_t, 2000> packedReference{};
    for (size_t n = 0; n < worlds.size(); ++n) {
        worlds[n] = randomWorld(g);
        reference[n] = quantize(worlds[n]);
        WorldState d = poisoned();
        dequantize(reference[n], d);
        restored[n] = serialized(d);
    }
    for (size_t n = 0; n < codes.size(); ++n) {
        codes[n] = g.u32();
        quats[n] = g.unitQuat();
        packedReference[n] = packQuat(quats[n]);
        const Quat q = unpackQuat(codes[n]);
        codeBits[n] = bitsOf(q.x) ^ (bitsOf(q.y) * 3u) ^ (bitsOf(q.z) * 5u) ^ (bitsOf(q.w) * 7u);
    }

    // Round up (the setting that moves a result the most), down, toward zero, and everything on (FTZ and DAZ too).
    for (const uint32_t csr : {0x5F80u, 0x3F80u, 0x7F80u, 0xFFC0u}) {
        INFO("MXCSR " << mxcsrText(csr));
        const MxcsrRestorer restorer;
        _mm_setcsr(csr);
        bool sameQuantized = true;
        bool sameRestored = true;
        bool sameApplied = true;
        for (size_t n = 0; n < worlds.size(); ++n) {
            sameQuantized = sameQuantized && quantize(worlds[n]) == reference[n];
            WorldState d = poisoned();
            dequantize(reference[n], d);
            sameRestored = sameRestored && serialized(d) == restored[n];
            WorldState applied = worlds[n];
            applyQuantization(applied);
            sameApplied = sameApplied && serialized(applied) == restored[n];
        }
        bool samePacked = true;
        bool sameUnpacked = true;
        for (size_t n = 0; n < codes.size(); ++n) {
            samePacked = samePacked && packQuat(quats[n]) == packedReference[n];
            const Quat q = unpackQuat(codes[n]);
            sameUnpacked = sameUnpacked &&
                           codeBits[n] == (bitsOf(q.x) ^ (bitsOf(q.y) * 3u) ^ (bitsOf(q.z) * 5u) ^ (bitsOf(q.w) * 7u));
        }
        CHECK(sameQuantized);
        CHECK(sameRestored);
        CHECK(samePacked);
        CHECK(sameUnpacked);
        // applyQuantization of a world equals the dequantised quantisation, which is what `restored` holds.
        CHECK(sameApplied);
        // The caller's settings are back when the calls return (the sticky flags may differ).
        CHECK((_mm_getcsr() & kControlBits) == (csr & kControlBits));
    }
}

TEST_CASE("packQuat under a hostile MXCSR gives the default's code at every half-code boundary")
{
    // A rounding mode moves packQuat's scaling, (v + 1/sqrt 2) / span * 1023, by an ulp at most, so it changes a code
    // only for a component within an ulp of a boundary between two codes. A few thousand random quaternions (the case
    // above) never land there, so they cannot tell a packQuat that lost its guard. These do: for each of the 1,023
    // boundaries n + 0.5, the component value v_n at it and the three floats on each side, as {v, 0, 0, sqrt(1 - v^2)}.
    // The dropped component is then always w (|v| stays below 0.7065, and w is at least 0.7077).
    constexpr double kBoundaryInvSqrt2 = 0.70710678118654752440;
    constexpr int kBoundaries = 1023;
    constexpr int kUlpsEachSide = 3;
    constexpr uint32_t kDefaultCsr = 0x1F80;

    struct Probe {
        Quat q;
        int boundary;
        uint32_t reference = 0;
    };
    std::vector<Probe> probes;
    probes.reserve(static_cast<size_t>(kBoundaries) * (2 * kUlpsEachSide + 1));
    for (int n = 0; n < kBoundaries; ++n) {
        const double exact = (n + 0.5) / 1023.0 * (2.0 * kBoundaryInvSqrt2) - kBoundaryInvSqrt2;
        float v = static_cast<float>(exact);
        for (int i = 0; i < kUlpsEachSide; ++i) {
            v = std::nextafter(v, -kr::test::kInf);
        }
        for (int i = 0; i < 2 * kUlpsEachSide + 1; ++i) {
            probes.push_back({Quat{v, 0.0f, 0.0f, std::sqrt(1.0f - v * v)}, n});
            v = std::nextafter(v, kr::test::kInf);
        }
    }
    REQUIRE(probes.size() == 7161);

    const MxcsrRestorer restorer;
    // The reference: the default MXCSR, which the guard replaces with the simulation's, so this is the sim's rounding.
    _mm_setcsr(kDefaultCsr);
    size_t nearBoundary = 0;
    for (Probe& probe : probes) {
        probe.reference = packQuat(probe.q);
        // The probes sit where they were meant to: x is the first kept component, and its code is on either side.
        const uint32_t xCode = (probe.reference >> 20) & 1023u;
        nearBoundary += (probe.reference >> 30) == 3 && (xCode == static_cast<uint32_t>(probe.boundary) ||
                                                         xCode == static_cast<uint32_t>(probe.boundary) + 1)
                            ? 1
                            : 0;
    }
    CHECK(nearBoundary == probes.size());

    // Round up (0x5F80, the one a GL driver is known to leave), round down, toward zero, and FTZ + DAZ with toward
    // zero.
    for (const uint32_t csr : {0x5F80u, 0x3F80u, 0x7F80u, 0xFFC0u}) {
        INFO("MXCSR " << mxcsrText(csr));
        _mm_setcsr(csr);
        size_t differing = 0;
        for (const Probe& probe : probes) {
            differing += packQuat(probe.q) == probe.reference ? 0 : 1;
        }
        CHECK(differing == 0);
    }
}
} // TEST_SUITE("sim/state")
