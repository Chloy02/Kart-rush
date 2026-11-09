// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The scripted driver and S1's mixed scenario (Task 15): the inputs and the starting worlds that the sim's scenarios,
// gates and benchmarks drive. S1's numbers are pinned as literals taken from S1's own code compiled with GCC -O2, so
// that a port that drifts from S1 fails here rather than silently changing every later fixture.
#include "sim/tools/ScriptedDriver.hpp"

#include "core/Hash.hpp"
#include "core/MathUtil.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/tools/MixedScenario.hpp"
#include "sim/world/EntityState.hpp"
#include "sim/world/EntityStore.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <span>
#include <type_traits>
#include <vector>
#include <xmmintrin.h>

using namespace kr::sim;
using kr::core::Vec3;

namespace {

constexpr uint64_t kSeed = 9;
constexpr int kTicks = 600;
constexpr uint16_t kBenchTicksLeft = 65535;

template <typename T> bool sameBytes(const T& a, const T& b)
{
    static_assert(std::is_trivially_copyable_v<T>);
    return std::ranges::equal(std::as_bytes(std::span<const T, 1>{&a, 1}), std::as_bytes(std::span<const T, 1>{&b, 1}));
}

WorldState makeWorld(Site site, int entities, bool bypassCaps = false)
{
    WorldState w = emptyWorld(kSeed);
    setupMixedScenario(w, HandlingDef{},
                       MixedScenarioOptions{.site = site, .entities = entities, .bypassCaps = bypassCaps});
    return w;
}

Vec3 siteCentre(Site site)
{
    return site == Site::Open ? proving::kOpenSiteCentre : proving::kDeckSiteCentre;
}

// A world with one kart at rest and every other seat empty.
WorldState worldWithKart(uint8_t seat, Vec3 position, float yaw)
{
    WorldState w = emptyWorld(kSeed);
    placeKart(w.karts[seat], HandlingDef{}, position, yaw, 0.0f);
    return w;
}

// S1's InputGen, run on its own: a kart at the site's centre is inside the herding radius, so the driver's steer and
// throttle are the bare random walk. The pairs are S1's `InputGen::next` output for seed 1000 and 1077 (steer,
// throttle).
struct S1Walk {
    uint32_t seed;
    std::array<std::array<int, 2>, 16> first16;
    uint64_t fnvOf600; // FNV-1a 64 over the 600 (steer, throttle) byte pairs
};
// clang-format off
constexpr S1Walk kWalk1000{1000, {{{0, 0}, {41, 0}, {41, 0}, {41, 0}, {41, 0}, {41, 127}, {-60, 127}, {-60, 127},
                                   {-60, 127}, {-60, 127}, {-60, 127}, {-60, 127}, {-60, 127}, {-60, 127},
                                   {77, 127}, {77, 127}}},
                           0x88a2e7dcdc6b0375ULL};
constexpr S1Walk kWalk1077{1077, {{{0, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0}, {46, 0}, {46, 0}, {46, 0}, {46, 0}, {43, 0},
                                   {43, 0}, {-1, 0}, {-1, 0}, {-1, 0}, {125, 0}, {125, 0}}},
                           0xddb3864397e3c308ULL};
// clang-format on

// Drives `driver` for kTicks on `w` as `seat` and checks the walk against S1's.
void checkS1Walk(ScriptedDriver driver, const WorldState& w, uint8_t seat, const S1Walk& expected)
{
    std::vector<uint8_t> bytes;
    for (Tick t = 0; t < kTicks; ++t) {
        const InputCmd c = driver.think(w, seat, t);
        bytes.push_back(static_cast<uint8_t>(c.steer));
        bytes.push_back(static_cast<uint8_t>(c.throttle));
        if (t < expected.first16.size()) {
            CHECK_MESSAGE(c.steer == expected.first16[t][0], "steer at tick ", t);
            CHECK_MESSAGE(c.throttle == expected.first16[t][1], "throttle at tick ", t);
        }
    }
    CHECK(kr::core::fnv1a64(std::as_bytes(std::span{bytes})) == expected.fnvOf600);
}

// Round towards +infinity, every exception masked, denormals kept: what a GL driver may leave on a thread.
constexpr unsigned int kHostileMxcsr = 0x5F80;
constexpr unsigned int kControlBits = 0xFFC0;

class MxcsrRestorer {
  public:
    MxcsrRestorer() : saved_(_mm_getcsr()) {}
    ~MxcsrRestorer() { _mm_setcsr(saved_); }
    MxcsrRestorer(const MxcsrRestorer&) = delete;
    MxcsrRestorer& operator=(const MxcsrRestorer&) = delete;

  private:
    unsigned int saved_;
};

bool idsStrictlyAscending(const WorldState& w)
{
    for (uint32_t i = 1; i < w.entityCount; ++i) {
        if (!(w.entities[i - 1].id < w.entities[i].id)) {
            return false;
        }
    }
    return true;
}

int countKind(const WorldState& w, EntityKind kind)
{
    return static_cast<int>(std::count_if(w.entities.begin(), w.entities.begin() + w.entityCount,
                                          [kind](const EntityState& e) { return e.kind == kind; }));
}

const EntityState* entityOf(const WorldState& w, uint8_t owner, uint8_t slot)
{
    return findEntity(w, makeEntityId(owner, 0, slot));
}

// The distance in the plane from a point to the bridge deck's footprint.
float distanceToDeck(const EntityState& e)
{
    using namespace proving;
    const float dx = std::max({kBridgeX0 - e.position.x, 0.0f, e.position.x - kBridgeX1});
    const float dz = std::max({kBridgeZ0 - e.position.z, 0.0f, e.position.z - kBridgeZ1});
    return std::sqrt(dx * dx + dz * dz);
}

float distanceToCentre(const EntityState& e, Vec3 centre)
{
    const float dx = e.position.x - centre.x, dz = e.position.z - centre.z;
    return std::sqrt(dx * dx + dz * dz);
}

} // namespace

TEST_SUITE("sim/scripted") {
TEST_CASE("two drivers with one seed give identical 600-input sequences on the same world")
{
    for (const Site site : {Site::Open, Site::Deck}) {
        const WorldState w = makeWorld(site, 20);
        ScriptedDriver a(ScriptedDriverOptions{.site = site, .seed = 1234});
        ScriptedDriver b(ScriptedDriverOptions{.site = site, .seed = 1234});
        ScriptedDriver other(ScriptedDriverOptions{.site = site, .seed = 1235});
        int differing = 0;
        for (Tick t = 0; t < kTicks; ++t) {
            const InputCmd ia = a.think(w, 3, t);
            CHECK(ia == b.think(w, 3, t));
            differing += ia == other.think(w, 3, t) ? 0 : 1;
        }
        // Not vacuous: the sequence depends on the seed.
        CHECK(differing > 0);
    }
}

TEST_CASE("mixedDriverFor seeds seat s with 1000 + 77 s, as S1's initMixedGen does")
{
    const WorldState w = makeWorld(Site::Deck, 20);
    for (uint8_t seat = 0; seat < kMaxKarts; ++seat) {
        ScriptedDriver byHelper = mixedDriverFor(seat, Site::Deck, 30);
        ScriptedDriver byHand(
            ScriptedDriverOptions{.site = Site::Deck, .seed = 1000u + 77u * seat, .firePressEveryTicks = 30});
        for (Tick t = 0; t < 200; ++t) {
            CHECK(byHelper.think(w, seat, t) == byHand.think(w, seat, t));
        }
    }
    // The two seeds the S1 literals above come from.
    CHECK(kWalk1000.seed == 1000u + 77u * 0);
    CHECK(kWalk1077.seed == 1000u + 77u * 1);
}

TEST_CASE("the random walk is S1's InputGen, draw for draw")
{
    for (const Site site : {Site::Open, Site::Deck}) {
        // At the site's centre, inside every herding radius.
        for (const uint8_t seat : {uint8_t{0}, uint8_t{1}}) {
            const S1Walk& expected = seat == 0 ? kWalk1000 : kWalk1077;
            Vec3 centre = siteCentre(site);
            centre.y = site == Site::Deck ? proving::kBridgeTop + rideHeight(HandlingDef{}) : rideHeight(HandlingDef{});
            const WorldState w = worldWithKart(seat, centre, 0.0f);
            checkS1Walk(mixedDriverFor(seat, site), w, seat, expected);
        }
    }
}

TEST_CASE("an empty seat and a seat out of range get the bare walk, and read no state")
{
    const WorldState empty = emptyWorld(kSeed);
    checkS1Walk(mixedDriverFor(0, Site::Open), empty, 0, kWalk1000);
    checkS1Walk(mixedDriverFor(0, Site::Deck), empty, 0, kWalk1000);
    // Seat 8 would index past the karts. Nothing to herd: the same bare walk, and no read out of range.
    checkS1Walk(ScriptedDriver(ScriptedDriverOptions{.site = Site::Open, .seed = 1000}), empty, 8, kWalk1000);
    checkS1Walk(ScriptedDriver(ScriptedDriverOptions{.site = Site::Open, .seed = 1000}), empty, 255, kWalk1000);
}

TEST_CASE("a kart far from the site centre and facing away steers fully towards it and never reverses")
{
    struct SiteCase {
        Site site;
        float groundY; // where a kart rests, for the site
        float radius;  // S1's herding radius
    };
    const HandlingDef h;
    const std::array<SiteCase, 2> sites{SiteCase{Site::Open, rideHeight(h), 14.0f},
                                        SiteCase{Site::Deck, proving::kBridgeTop + rideHeight(h), 20.0f}};
    constexpr int kDraws = 3000; // enough that the bare walk reverses many times

    for (const SiteCase& sc : sites) {
        const Vec3 centre = siteCentre(sc.site);
        int checkedAway = 0, checkedToward = 0;
        for (int offsetStep = 0; offsetStep < 8; ++offsetStep) {
            const float a = 0.8f * static_cast<float>(offsetStep) + 0.3f;
            const Vec3 position{centre.x + 30.0f * std::cos(a), sc.groundY, centre.z + 30.0f * std::sin(a)};
            for (int yawStep = 0; yawStep < 9; ++yawStep) {
                const float yaw = 0.7f * static_cast<float>(yawStep);
                const float toX = centre.x - position.x, toZ = centre.z - position.z;
                const float rightDot = std::cos(yaw) * toX - std::sin(yaw) * toZ;
                const float forwardDot = std::sin(yaw) * toX + std::cos(yaw) * toZ;
                if (std::abs(rightDot) < 1.0f || std::abs(forwardDot) < 1.0f) {
                    continue; // a tie in the test's own geometry: the sign is then rounding, not behaviour
                }
                const WorldState w = worldWithKart(2, position, yaw);
                ScriptedDriver driver = mixedDriverFor(2, sc.site);
                bool sawReverse = false, sawNeutral = false, steerAlwaysFull = true, throttleOk = true;
                for (Tick t = 0; t < kDraws; ++t) {
                    const InputCmd c = driver.think(w, 2, t);
                    // 30 m is beyond both radii, so every tick is herded: full steer towards the centre.
                    steerAlwaysFull = steerAlwaysFull && c.steer == (rightDot > 0.0f ? 127 : -127);
                    sawReverse = sawReverse || c.throttle < 0;
                    sawNeutral = sawNeutral || c.throttle == 0;
                    throttleOk = throttleOk && (c.throttle == 0 || c.throttle == 127);
                }
                CHECK_MESSAGE(steerAlwaysFull, "offset ", offsetStep, " yaw ", yawStep);
                if (forwardDot < 0.0f) {
                    // Facing away, a reverse would drive the kart further off.
                    CHECK_MESSAGE(!sawReverse, "offset ", offsetStep, " yaw ", yawStep);
                    // S1 replaces a reverse, and only a reverse, with full throttle: a neutral throttle stays neutral
                    // (not turned into full throttle), and every other value is the full 127 (not a weaker one).
                    CHECK_MESSAGE(sawNeutral, "offset ", offsetStep, " yaw ", yawStep);
                    CHECK_MESSAGE(throttleOk, "offset ", offsetStep, " yaw ", yawStep);
                    ++checkedAway;
                } else {
                    // The rule is for a kart facing away only: facing the centre, the walk still reverses, which
                    // shows the herding is what stops it above and not a driver that never reverses.
                    CHECK(sawReverse);
                    ++checkedToward;
                }
            }
        }
        CHECK(checkedAway > 10);
        CHECK(checkedToward > 10);

        // Inside the radius there is no herding: the steer is the walk's, not always full.
        const WorldState inside = worldWithKart(2, Vec3{centre.x + sc.radius - 0.5f, sc.groundY, centre.z}, 0.0f);
        ScriptedDriver free = mixedDriverFor(2, sc.site);
        int notFull = 0;
        for (Tick t = 0; t < kTicks; ++t) {
            const InputCmd c = free.think(inside, 2, t);
            notFull += (c.steer != 127 && c.steer != -127) ? 1 : 0;
        }
        CHECK(notFull > kTicks / 2);

        // Just past the radius it herds, just inside it does not (S1: toCentre.Length() > radius, strictly).
        const WorldState past = worldWithKart(2, Vec3{centre.x + sc.radius + 0.5f, sc.groundY, centre.z}, 0.0f);
        ScriptedDriver herded = mixedDriverFor(2, sc.site);
        for (Tick t = 0; t < 50; ++t) {
            CHECK(std::abs(herded.think(past, 2, t).steer) == 127);
        }
    }
}

TEST_CASE("the next tick starts from the herded input, as S1 stores it")
{
    // Seed 1000's walk keeps its steer at 41 on ticks 1 to 4 (S1's InputGen, above). Herd tick 2 only: tick 3 must
    // carry the herded steer on, because S1 stores the herded input as the next tick's previous one.
    const HandlingDef h;
    const Vec3 centre = siteCentre(Site::Open);
    const WorldState inside = worldWithKart(0, Vec3{centre.x, rideHeight(h), centre.z}, 0.0f);
    const WorldState outside = worldWithKart(0, Vec3{centre.x + 30.0f, rideHeight(h), centre.z + 5.0f}, 0.0f);
    ScriptedDriver driver = mixedDriverFor(0, Site::Open);
    CHECK(driver.think(inside, 0, 0).steer == 0);
    CHECK(driver.think(inside, 0, 1).steer == 41);
    const InputCmd herded = driver.think(outside, 0, 2);
    CHECK(std::abs(herded.steer) == 127);
    CHECK(driver.think(inside, 0, 3).steer == herded.steer);
}

TEST_CASE("herding is decided in the sim's floating-point state, whatever the calling thread's MXCSR is")
{
    // 14 m from the open site's centre in x and 2^-12 m in z: the squared length is 196 + 2^-24, which round to
    // nearest keeps at 196 (not past the 14 m radius) and round up takes to 196 + 2^-16 (past it).
    const HandlingDef h;
    const float tiny = 1.0f / 4096.0f;
    const WorldState w = worldWithKart(
        0, Vec3{proving::kOpenSiteCentre.x + 14.0f, rideHeight(h), proving::kOpenSiteCentre.z - tiny}, 0.0f);

    ScriptedDriver clean = mixedDriverFor(0, Site::Open);
    const InputCmd reference = clean.think(w, 0, 0);
    CHECK(reference.steer == 0); // the bare walk's first steer: not herded

    ScriptedDriver hostile = mixedDriverFor(0, Site::Open);
    InputCmd underHostile;
    unsigned int after = 0;
    {
        MxcsrRestorer restorer;
        _mm_setcsr(kHostileMxcsr);
        underHostile = hostile.think(w, 0, 0);
        after = _mm_getcsr();
    }
    CHECK(underHostile == reference);
    CHECK((after & kControlBits) == kHostileMxcsr); // and the caller's state is kept
}

TEST_CASE("firePressEveryTicks N gives every seat exactly one press in any N consecutive ticks")
{
    const WorldState w = makeWorld(Site::Deck, 20);
    for (const uint16_t every : {uint16_t{60}, uint16_t{30}, uint16_t{15}, uint16_t{2}}) {
        for (uint8_t seat = 0; seat < kMaxKarts; ++seat) {
            ScriptedDriver driver = mixedDriverFor(seat, Site::Deck, every);
            std::vector<InputCmd> inputs;
            for (Tick t = 0; t < kTicks; ++t) {
                inputs.push_back(driver.think(w, seat, t));
            }
            const auto pressed = [&](int t) { return (inputs[static_cast<size_t>(t)].buttons & kFirePressed) != 0; };
            for (int start = 0; start + every <= kTicks; ++start) {
                int presses = 0;
                for (int t = start; t < start + every; ++t) {
                    presses += pressed(t) ? 1 : 0;
                }
                REQUIRE_MESSAGE(presses == 1, "seat ", int{seat}, " every ", every, " from tick ", start);
            }
            // A legal tap history: Held with the press, then Released (one tick held) on the next tick, nothing else.
            for (int t = 0; t < kTicks; ++t) {
                const InputCmd& c = inputs[static_cast<size_t>(t)];
                if (pressed(t)) {
                    CHECK(c.buttons == (kFireHeld | kFirePressed));
                    CHECK(c.charge == 0);
                } else if (t > 0 && pressed(t - 1) && every > 1) {
                    CHECK(c.buttons == kFireReleased);
                    CHECK(c.charge == 1);
                } else {
                    CHECK(c.buttons == 0);
                    CHECK(c.charge == 0);
                }
            }
        }
    }
}

TEST_CASE("the seats do not all press on the same tick, and the press leaves the steer and throttle walk alone")
{
    const WorldState w = makeWorld(Site::Deck, 20);
    std::array<Tick, kMaxKarts> firstPress{};
    for (uint8_t seat = 0; seat < kMaxKarts; ++seat) {
        ScriptedDriver quiet = mixedDriverFor(seat, Site::Deck, 0);
        ScriptedDriver firing = mixedDriverFor(seat, Site::Deck, 15);
        bool found = false;
        for (Tick t = 0; t < kTicks; ++t) {
            const InputCmd q = quiet.think(w, seat, t);
            const InputCmd f = firing.think(w, seat, t);
            CHECK(q.buttons == 0);
            CHECK(q.charge == 0);
            CHECK(f.steer == q.steer);
            CHECK(f.throttle == q.throttle);
            if (!found && (f.buttons & kFirePressed) != 0) {
                firstPress[seat] = t;
                found = true;
            }
        }
        CHECK(found);
    }
    std::ranges::sort(firstPress);
    CHECK(std::ranges::adjacent_find(firstPress) == firstPress.end());
}

TEST_CASE("firePressEveryTicks 0 never fires")
{
    const WorldState w = makeWorld(Site::Open, 20);
    ScriptedDriver driver = mixedDriverFor(4, Site::Open, 0);
    for (Tick t = 0; t < 3000; ++t) {
        const InputCmd c = driver.think(w, 4, t);
        REQUIRE(c.buttons == 0);
        REQUIRE(c.charge == 0);
    }
}

TEST_CASE("deck with 20 entities: 8 active karts at 3 m + ride height, and 20 bouncers")
{
    const HandlingDef h;
    const WorldState w = makeWorld(Site::Deck, 20);
    const float ride = rideHeight(h);
    for (int i = 0; i < kMaxKarts; ++i) {
        const KartState& k = w.karts[static_cast<size_t>(i)];
        CHECK_MESSAGE(k.active == 1, "seat ", i);
        CHECK(k.position.y == proving::kBridgeTop + ride);
        CHECK(k.position.x == 42.0f + 9.0f * static_cast<float>(i % 4));
        CHECK(k.position.z == (i < 4 ? -41.6f : -38.4f));
        // S1: odd seats face -pi/2 + 0.3, even seats pi/2 - 0.3 (so the pairs on the deck head for each other).
        const float yaw = (i % 2) != 0 ? -kr::core::kHalfPi + 0.3f : kr::core::kHalfPi - 0.3f;
        const Vec3 forward{std::sin(yaw), 0.0f, std::cos(yaw)};
        CHECK(k.velocity.x == doctest::Approx(8.0f * forward.x).epsilon(1e-5));
        CHECK(k.velocity.z == doctest::Approx(8.0f * forward.z).epsilon(1e-5));
        CHECK(k.velocity.y == 0.0f);
    }
    CHECK(w.entityCount == 20);
    CHECK(countKind(w, EntityKind::TestBouncer) == 20);
    CHECK(idsStrictlyAscending(w));
    for (uint32_t i = 0; i < w.entityCount; ++i) {
        const EntityState& e = w.entities[i];
        CHECK(e.ticksLeft == kBenchTicksLeft);
        CHECK(e.spawnTick == 0);
        CHECK(e.ownerSeat == ownerOf(EntityId{e.id}));
        // S1's box over the deck: x within 20 m of the centre, 3.5 to 5.5 m up, z across the deck's width.
        CHECK(e.position.x >= 40.0f);
        CHECK(e.position.x <= 80.0f);
        CHECK(e.position.y >= 3.5f);
        CHECK(e.position.y <= 5.5f);
        CHECK(e.position.z >= -42.5f);
        CHECK(e.position.z <= -37.5f);
    }
    // Owner e % 8: seats 0 to 3 hold three bouncers (e = s, s + 8, s + 16), the others two.
    for (uint8_t seat = 0; seat < kMaxKarts; ++seat) {
        CHECK(countOwned(w, seat, EntityClass::Projectile) == (seat < 4 ? 3 : 2));
    }
}

TEST_CASE("S1's seeded bouncers: the first and second entity's position and velocity, bit for bit")
{
    // From S1's own setupMixed draws, compiled with GCC -O2: it evaluates the three arguments of a Vec3 constructor
    // right to left, so the first draw is z, then y, then x. Both sites draw the same sequence.
    const WorldState open = makeWorld(Site::Open, 20);
    const WorldState deck = makeWorld(Site::Deck, 20);
    const EntityState* const o0 = entityOf(open, 0, 0);
    const EntityState* const o1 = entityOf(open, 1, 0);
    const EntityState* const d0 = entityOf(deck, 0, 0);
    const EntityState* const d1 = entityOf(deck, 1, 0);
    REQUIRE(o0 != nullptr);
    REQUIRE(o1 != nullptr);
    REQUIRE(d0 != nullptr);
    REQUIRE(d1 != nullptr);

    CHECK(o0->position == Vec3{-103.69973f, 1.42252374f, -18.2477398f});
    CHECK(o0->velocity == Vec3{2.7294426f, 3.5544157f, 11.1322117f});
    CHECK(o1->position == Vec3{-102.013405f, 1.3135612f, 7.39140511f});
    CHECK(o1->velocity == Vec3{-11.682539f, 5.63073254f, -8.32574844f});
    CHECK(d0->position == Vec3{76.3002701f, 4.11501598f, -42.2809677f});
    CHECK(d0->velocity == Vec3{2.7294426f, 3.5544157f, 11.1322117f});
    CHECK(d1->position == Vec3{77.9865952f, 4.04237413f, -39.0760727f});
    CHECK(d1->velocity == Vec3{-11.682539f, 5.63073254f, -8.32574844f});
}

TEST_CASE("open with 20 entities: 8 active karts at ride height on S1's spawn grid")
{
    const HandlingDef h;
    const WorldState w = makeWorld(Site::Open, 20);
    for (int i = 0; i < kMaxKarts; ++i) {
        const KartState& k = w.karts[static_cast<size_t>(i)];
        CHECK_MESSAGE(k.active == 1, "seat ", i);
        CHECK(k.position.x == proving::kOpenX - 9.0f + 6.0f * static_cast<float>(i % 4));
        CHECK(k.position.y == rideHeight(h));
        CHECK(k.position.z == -6.0f + 12.0f * static_cast<float>(i / 4));
        const float yaw = static_cast<float>(i) * 0.8f;
        CHECK(k.velocity.x == doctest::Approx(8.0f * std::sin(yaw)).epsilon(1e-5));
        CHECK(k.velocity.z == doctest::Approx(8.0f * std::cos(yaw)).epsilon(1e-5));
    }
    CHECK(w.entityCount == 20);
    CHECK(countKind(w, EntityKind::TestBouncer) == 20);
    for (uint32_t i = 0; i < w.entityCount; ++i) {
        const EntityState& e = w.entities[i];
        CHECK(e.ticksLeft == kBenchTicksLeft);
        CHECK(e.position.x >= proving::kOpenX - 20.0f);
        CHECK(e.position.x <= proving::kOpenX + 20.0f);
        CHECK(e.position.y >= 0.5f);
        CHECK(e.position.y <= 3.5f);
        CHECK(e.position.z >= -20.0f);
        CHECK(e.position.z <= 20.0f);
    }
}

TEST_CASE("64 entities within the caps: 32 bouncers, 24 mines and 8 turrets, far from the herding paths")
{
    for (const Site site : {Site::Deck, Site::Open}) {
        const WorldState w = makeWorld(site, 64);
        CHECK(w.entityCount == 64);
        CHECK(idsStrictlyAscending(w));
        CHECK(countKind(w, EntityKind::TestBouncer) == 32);
        CHECK(countKind(w, EntityKind::TestMine) == 24);
        CHECK(countKind(w, EntityKind::TestTurret) == 8);
        for (uint8_t seat = 0; seat < kMaxKarts; ++seat) {
            CHECK_MESSAGE(countOwned(w, seat, EntityClass::Projectile) == 4, "seat ", int{seat});
            CHECK_MESSAGE(countOwned(w, seat, EntityClass::Trap) == 3, "seat ", int{seat});
            CHECK_MESSAGE(countOwned(w, seat, EntityClass::Deployable) == 1, "seat ", int{seat});
        }
        float minX = 1e9f, maxX = -1e9f;
        for (uint32_t i = 0; i < w.entityCount; ++i) {
            const EntityState& e = w.entities[i];
            CHECK(e.ticksLeft == kBenchTicksLeft);
            CHECK(e.spawnTick == 0);
            CHECK(e.ownerSeat == ownerOf(EntityId{e.id}));
            if (e.kind == EntityKind::TestBouncer) {
                continue;
            }
            // Mines and turrets sit still, on the ground, in a row.
            CHECK(e.velocity == Vec3{});
            CHECK(e.position.y == kindDef(e.kind).radius);
            minX = std::min(minX, e.position.x);
            maxX = std::max(maxX, e.position.x);
            if (site == Site::Deck) {
                CHECK(e.position.z == -20.0f);
                CHECK(distanceToDeck(e) >= 17.0f);
                CHECK(e.position.y < proving::kBridgeTop - 2.0f); // 3 m below the deck, on the floor
            } else {
                CHECK(e.position.z == 40.0f);
                CHECK(distanceToCentre(e, proving::kOpenSiteCentre) >= 35.0f);
            }
        }
        // The row's ends: S1's centre line is z = -40 and the deck spans x 20 to 100, so 21 to 99 stays on it.
        CHECK(minX == (site == Site::Deck ? 21.0f : -160.0f));
        CHECK(maxX == (site == Site::Deck ? 99.0f : -80.0f));
    }
}

TEST_CASE("entity counts between the cases: bouncers first, then mines, then turrets, each owner e % 8")
{
    for (const int count : {0, 1, 32, 33, 40, 56, 57, 63}) {
        const WorldState w = makeWorld(Site::Deck, count);
        REQUIRE(w.entityCount == static_cast<uint32_t>(count));
        CHECK(countKind(w, EntityKind::TestBouncer) == std::min(count, 32));
        CHECK(countKind(w, EntityKind::TestMine) == std::clamp(count - 32, 0, 24));
        CHECK(countKind(w, EntityKind::TestTurret) == std::max(count - 56, 0));
        CHECK(idsStrictlyAscending(w));
        // Slots at and beyond entityCount stay the canonical empty slot.
        for (uint32_t i = w.entityCount; i < kMaxEntities; ++i) {
            CHECK(sameBytes(w.entities[i], EntityState{}));
        }
    }
    // The array holds 64: a larger request is the full world, and a negative one is none.
    CHECK(makeWorld(Site::Open, 65).entityCount == 64);
    CHECK(makeWorld(Site::Open, 1000).entityCount == 64);
    CHECK(makeWorld(Site::Open, -3).entityCount == 0);
}

TEST_CASE("the karts do not depend on the entity count or the cap bypass, and setting up twice changes nothing")
{
    for (const Site site : {Site::Open, Site::Deck}) {
        const WorldState base = makeWorld(site, 20);
        CHECK(sameBytes(base.karts, makeWorld(site, 0).karts));
        CHECK(sameBytes(base.karts, makeWorld(site, 64).karts));
        CHECK(sameBytes(base.karts, makeWorld(site, 64, true).karts));

        WorldState again = base;
        setupMixedScenario(again, HandlingDef{}, MixedScenarioOptions{.site = site, .entities = 20});
        CHECK(sameBytes(again, base));
        // A world that already holds the stress load is replaced, not added to.
        WorldState replaced = makeWorld(site, 64, true);
        setupMixedScenario(replaced, HandlingDef{}, MixedScenarioOptions{.site = site, .entities = 20});
        CHECK(sameBytes(replaced, base));
    }
}

TEST_CASE("stress: bypassCaps writes 64 bouncers with unique, sorted ids, owner e % 8 and slot e / 8")
{
    for (const Site site : {Site::Deck, Site::Open}) {
        // The count is the stress load's, whatever `entities` says.
        for (const int requested : {64, 20}) {
            const WorldState w = makeWorld(site, requested, true);
            REQUIRE(w.entityCount == 64);
            CHECK(countKind(w, EntityKind::TestBouncer) == 64);
            CHECK(idsStrictlyAscending(w));
            for (int e = 0; e < 64; ++e) {
                const auto owner = static_cast<uint8_t>(e % 8);
                const auto slot = static_cast<uint8_t>(e / 8);
                const EntityState* const found = entityOf(w, owner, slot);
                REQUIRE_MESSAGE(found != nullptr, "entity ", e);
                CHECK(found->id == makeEntityId(owner, 0, slot).value);
                CHECK(found->ownerSeat == owner);
                CHECK(found->spawnTick == 0);
                CHECK(found->ticksLeft == kBenchTicksLeft);
                CHECK(found->aux == 0);
                CHECK(found->bounces == 0);
                CHECK(found->flags == 0);
            }
            // The draws are S1's, in entity order: the last of 64 is owner 7, slot 7.
            const EntityState* const last = entityOf(w, 7, 7);
            REQUIRE(last != nullptr);
            if (site == Site::Open) {
                CHECK(last->position == Vec3{-138.136276f, 3.3858788f, -15.7959747f});
            } else {
                CHECK(last->position == Vec3{41.8637238f, 5.4239192f, -41.9744949f});
            }
            CHECK(last->velocity == Vec3{-4.99217224f, 3.60504174f, 2.67639351f});
        }
        // Past the caps on purpose: eight projectiles per owner, which no play can reach.
        const WorldState w = makeWorld(site, 64, true);
        for (uint8_t seat = 0; seat < kMaxKarts; ++seat) {
            CHECK(countOwned(w, seat, EntityClass::Projectile) == 8);
        }
    }
}

TEST_CASE("setting up a mixed scenario pins the sim's floating-point state and keeps the caller's")
{
    // Round up changes the bits of S1's position arithmetic (a + b * draw), so a setup that rounded in the caller's
    // state would differ from one made in the sim's.
    struct Case {
        Site site;
        int entities;
        bool bypassCaps;
    };
    for (const Case c : {Case{Site::Open, 20, false}, Case{Site::Deck, 64, false}, Case{Site::Deck, 64, true}}) {
        const WorldState reference = makeWorld(c.site, c.entities, c.bypassCaps);
        WorldState hostile;
        unsigned int after = 0;
        {
            MxcsrRestorer restorer;
            _mm_setcsr(kHostileMxcsr);
            hostile = makeWorld(c.site, c.entities, c.bypassCaps);
            after = _mm_getcsr();
        }
        CHECK(sameBytes(hostile, reference));
        CHECK((after & kControlBits) == kHostileMxcsr);
    }
}
} // TEST_SUITE("sim/scripted")
