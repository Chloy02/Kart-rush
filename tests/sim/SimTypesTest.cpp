// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The plain simulation types and the contracts that every later M1 task codes against (Task 1a): the sizes the state
// hash and the wire depend on, the input repeat rule, entity ids, the canonical empty world (two equal worlds must
// serialise to equal bytes), kart placement, the per-tick event buffer, and the state a Simulation starts from.
#include "sim/SimTypes.hpp"

#include "core/BuildFingerprint.hpp"
#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"
#include "core/Quat.hpp"
#include "core/Rng.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/Simulation.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/EntityState.hpp"
#include "sim/world/ProvingGrounds.hpp"
#include "support/MathTestSupport.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <initializer_list>
#include <span>
#include <string>
#include <type_traits>
#include <xmmintrin.h>

using namespace kr::sim;
using kr::core::kPi;
using kr::core::Quat;
using kr::core::Vec3;
using kr::test::nearlyEqual;

namespace {

// The bytes of a plain value. The state types have no padding (their static_asserts pin the sizes), so their bytes
// are exactly what a serialiser writes and a hash reads.
template <typename T> std::span<const std::byte, sizeof(T)> bytesOf(const T& value)
{
    static_assert(std::is_trivially_copyable_v<T>);
    return std::as_bytes(std::span<const T, 1>{&value, 1});
}

template <typename T> bool allZeroBytes(const T& value)
{
    return std::ranges::all_of(bytesOf(value), [](std::byte b) { return b == std::byte{0}; });
}

template <typename T> bool sameBytes(const T& a, const T& b)
{
    return std::ranges::equal(bytesOf(a), bytesOf(b));
}

// Round towards +infinity, every exception masked, denormals kept: what a GL driver may leave on the client's
// simulation thread (ADR-002 rule 4). Any rounding the simulation does in this state would change bits.
constexpr unsigned int kHostileMxcsr = 0x5F80;
// Every MXCSR bit but the six sticky exception flags, which arithmetic sets as a side effect.
constexpr unsigned int kControlBits = 0xFFC0;

// Puts MXCSR back when a case ends, however it ends, so that a case that changes it cannot leak into the others.
class MxcsrRestorer {
  public:
    MxcsrRestorer() : saved_(_mm_getcsr()) {}
    ~MxcsrRestorer() { _mm_setcsr(saved_); }

    MxcsrRestorer(const MxcsrRestorer&) = delete;
    MxcsrRestorer& operator=(const MxcsrRestorer&) = delete;

  private:
    unsigned int saved_;
};

// 16 lower-case hex digits, as CMake prints the fingerprint.
std::string hex16(uint64_t value)
{
    std::array<char, 16> digits{};
    char* const end = std::to_chars(digits.data(), digits.data() + digits.size(), value, 16).ptr;
    const std::string text(digits.data(), end);
    return std::string(16 - text.size(), '0') + text;
}

bool sameKindDef(const EntityKindDef& a, const EntityKindDef& b)
{
    return a.cls == b.cls && a.radius == b.radius && a.gravityScale == b.gravityScale &&
           a.lifetimeTicks == b.lifetimeTicks && a.bouncesOffArena == b.bouncesOffArena &&
           a.harmlessToOwner == b.harmlessToOwner;
}

} // namespace

TEST_SUITE("sim/types") {
TEST_CASE("the state types have the sizes the wire and the state hash depend on, and are plain data")
{
    CHECK(sizeof(InputCmd) == 4);
    CHECK(sizeof(KartState) == 100);
    CHECK(sizeof(EntityState) == 40);
    CHECK(sizeof(SimEvent) == 12);
    CHECK(sizeof(WorldState) == 3544); // M3: 3,448 + the 96-byte match block after pairCooldown (D2)
    CHECK(std::is_trivially_copyable_v<InputCmd>);
    CHECK(std::is_trivially_copyable_v<KartState>);
    CHECK(std::is_trivially_copyable_v<EntityState>);
    CHECK(std::is_trivially_copyable_v<SimEvent>);
    CHECK(std::is_trivially_copyable_v<WorldState>);
}

TEST_CASE("levelsOnly keeps steer, throttle and the held level, and clears the edges and the charge")
{
    CHECK(levelsOnly(InputCmd{-5, 100, kFireHeld | kFirePressed, 0}) == InputCmd{-5, 100, kFireHeld, 0});
    CHECK(levelsOnly(InputCmd{0, 0, kFireReleased, 37}) == InputCmd{});
    static_assert(levelsOnly(InputCmd{1, 2, kFireHeld, 0}) == InputCmd{1, 2, kFireHeld, 0});
}

TEST_CASE("an entity id packs the owner, the spawn tick and the slot, and orders by them in that order")
{
    static_assert(makeEntityId(3, 70000, 2).value == 0x03117002u);
    const EntityId id = makeEntityId(3, 70000, 2);
    CHECK(id.value == 0x03117002u);
    CHECK(ownerOf(id) == 3);
    CHECK(slotOf(id) == 2);
    // Two checks: a comparison chain would not compile (m22).
    CHECK(makeEntityId(1, 10, 0) < makeEntityId(1, 10, 1));
    CHECK(makeEntityId(1, 10, 1) < makeEntityId(2, 0, 0));
}

TEST_CASE("kindDef gives M1's test entity kinds their table values, and None the all-zero definition")
{
    CHECK(sameKindDef(kindDef(EntityKind::TestRocket), {EntityClass::Projectile, 0.25f, 0.0f, 180, false, false}));
    CHECK(sameKindDef(kindDef(EntityKind::TestBouncer), {EntityClass::Projectile, 0.25f, 0.5f, 600, true, false}));
    CHECK(sameKindDef(kindDef(EntityKind::TestMine), {EntityClass::Trap, 0.40f, 0.0f, 1800, false, true}));
    CHECK(sameKindDef(kindDef(EntityKind::TestTurret), {EntityClass::Deployable, 0.50f, 0.0f, 600, false, true}));
    const EntityKindDef zero{EntityClass::Projectile, 0.0f, 0.0f, 0, false, false};
    CHECK(sameKindDef(kindDef(EntityKind::None), zero));
    // A kind no table row has, as a corrupt snapshot could carry, must not read past the table.
    CHECK(sameKindDef(kindDef(static_cast<EntityKind>(200)), zero));
}

TEST_CASE("emptyWorld is all-zero bytes apart from the RNG words of the sim's stream, whose increment is odd")
{
    WorldState world = emptyWorld(7);
    const kr::core::Rng expected(7, kSimRngStream);
    CHECK(world.rngState == expected.state());
    CHECK(world.rngInc == expected.increment());
    CHECK((world.rngInc & 1u) == 1u);
    world.rngState = 0;
    world.rngInc = 0;
    CHECK(allZeroBytes(world));
}

TEST_CASE("clearKart leaves the 100 zero bytes of the canonical inactive kart")
{
    KartState kart;
    std::memset(static_cast<void*>(&kart), 0xA5, sizeof kart);
    clearKart(kart);
    CHECK(allZeroBytes(kart));
}

TEST_CASE("the ride height at rest is ADR-003's 0.60 m")
{
    CHECK(nearlyEqual(rideHeight(HandlingDef{}), 0.60f, 0.005f));
}

TEST_CASE("yawRotation turns about +Y, so that forward is (sin yaw, 0, cos yaw)")
{
    for (const float yaw : {0.0f, 0.8f, kPi / 2, -2.5f, kPi}) {
        CAPTURE(yaw);
        const Quat q = yawRotation(yaw);
        CHECK(q.x == 0.0f);
        CHECK(q.z == 0.0f);
        const Vec3 forward = kr::core::rotate(q, Vec3{0.0f, 0.0f, 1.0f});
        CHECK(nearlyEqual(forward, Vec3{std::sin(yaw), 0.0f, std::cos(yaw)}, 1e-6f));
    }
}

TEST_CASE("placeKart builds an active, driving kart at rest compression, moving along its heading")
{
    const HandlingDef h{};
    KartState kart;
    clearKart(kart);
    placeKart(kart, h, {1, 2, 3}, kPi / 2, 10);
    CHECK(kart.position == Vec3{1, 2, 3});
    CHECK(nearlyEqual(kart.velocity, Vec3{10, 0, 0}, 1e-5f));
    for (const float compression : kart.suspension) {
        CHECK(compression == restCompression(h));
    }
    CHECK(kart.flags == 0x1F);
    CHECK(kart.active == 1);
    CHECK(kart.health == 100);
    CHECK(kart.lastAttacker == -1);
    CHECK(kart.life == LifeState::Driving);
    CHECK(kart.boostTicks == 0);

    placeKart(kart, h, {}, 0.0f, 0.0f, 30);
    CHECK(kart.boostTicks == 30);
}

TEST_CASE("kart placement pins the sim's FP state: a hostile caller's MXCSR changes no bit and is kept")
{
    const HandlingDef h{};
    // In the caller's own state, which in the test runner is the default one.
    KartState reference;
    placeKart(reference, h, {1.5f, 0.7f, -3.25f}, 0.8f, 12.5f, 30);
    const float referenceRide = rideHeight(h);
    const Quat referenceYaw = yawRotation(0.8f);

    KartState hostile;
    float hostileRide = 0.0f;
    Quat hostileYaw;
    WorldState hostileWorld;
    unsigned int after = 0;
    {
        MxcsrRestorer restorer;
        _mm_setcsr(kHostileMxcsr);
        placeKart(hostile, h, {1.5f, 0.7f, -3.25f}, 0.8f, 12.5f, 30);
        hostileRide = rideHeight(h);
        hostileYaw = yawRotation(0.8f);
        hostileWorld = emptyWorld(7);
        after = _mm_getcsr();
    } // The checks run in the caller's own state again.

    CHECK((after & kControlBits) == kHostileMxcsr);
    CHECK(sameBytes(hostile, reference));
    CHECK(sameBytes(hostileRide, referenceRide));
    CHECK(sameBytes(hostileYaw, referenceYaw));
    CHECK(sameBytes(hostileWorld, emptyWorld(7)));
}

TEST_CASE("an EventBuffer keeps 32 events, counts the overflow, and sorts by value, never by push order")
{
    // 33 distinct events that differ in every field the order looks at.
    std::array<SimEvent, kMaxEventsPerTick + 1> events{};
    for (uint32_t i = 0; i < events.size(); ++i) {
        events[i] = SimEvent{.tick = 50 - i % 3,
                             .kind = static_cast<EventKind>(1 + i % 5),
                             .seatA = static_cast<uint8_t>((i * 5) % 8),
                             .seatB = static_cast<uint8_t>(i % 2 == 0 ? kNoSeat : (i * 3) % 8),
                             .entity = i * 2654435761u};
    }
    EventBuffer forward;
    for (const SimEvent& e : events) {
        forward.push(e);
    }
    CHECK(forward.count == 32);
    CHECK(forward.dropped == 1);
    // The 33rd push is the one dropped.
    CHECK(std::ranges::equal(forward.view(), std::span{events}.first(kMaxEventsPerTick)));

    // The same 32 events, pushed backwards.
    EventBuffer backward;
    for (int i = kMaxEventsPerTick - 1; i >= 0; --i) {
        backward.push(events[static_cast<size_t>(i)]);
    }
    forward.sortCanonical();
    backward.sortCanonical();
    CHECK(std::ranges::is_sorted(forward.view()));
    CHECK(std::ranges::equal(forward.view(), backward.view()));

    forward.clear();
    CHECK(forward.count == 0);
    CHECK(forward.dropped == 0);
    CHECK(forward.view().empty());
}

TEST_CASE("the proving grounds' spawn table is S1's open-site grid, which every later arena version keeps")
{
    const ArenaDef arena = provingGrounds();
    for (int seat = 0; seat < kMaxKarts; ++seat) {
        CAPTURE(seat);
        const SpawnPoint& spawn = arena.spawns[static_cast<size_t>(seat)];
        const Vec3 ground{proving::kOpenX - 9.0f + 6.0f * static_cast<float>(seat % 4), 0.0f,
                          -6.0f + 12.0f * static_cast<float>(seat / 4)};
        CHECK(spawn.ground == ground);
        CHECK(spawn.yawRad == 0.8f * static_cast<float>(seat));
    }
}

TEST_CASE("a fresh Simulation starts as emptyWorld(matchSeed), and a step advances one tick")
{
    Simulation simulation(provingGrounds(), HandlingDef{}, 9);
    CHECK(sameBytes(simulation.state(), emptyWorld(9)));
    const std::array<InputCmd, kMaxKarts> inputs{};
    EventBuffer events;
    simulation.step(inputs, events);
    CHECK(simulation.state().tick == 1);
}

TEST_CASE("the build fingerprint is set, and every run's output names it")
{
    CHECK(kr::core::kBuildFingerprint != 0);
    CHECK_FALSE(kr::core::kBuildInfo.empty());
    // In the output of every kr_tests run, so that the logs of the dev, asan and ci builds, the Linux container and
    // Wine show which fingerprint each build has: builds of the same sources must all have the same one (ADR-002).
    const std::string line =
        "kBuildFingerprint 0x" + hex16(kr::core::kBuildFingerprint) + " (" + std::string(kr::core::kBuildInfo) + ")";
    // doctest::String: this doctest prints a bare const char* as a bool.
    MESSAGE(doctest::String(line.c_str()));
}
} // TEST_SUITE("sim/types")
