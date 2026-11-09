// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Jolt static world and its sorted queries (M1 Task 2, ADR-002 rule 2): the proving grounds' 177 bodies in a fixed
// order, query results that depend on nothing but the geometry (not on the broadphase tree, the thread, or the
// caller's floating-point state), the overlap cap, and the golden hash of 1,000 seeded casts.
#include "sim/world/PhysicsWorld.hpp"

#include "core/DetMath.hpp"
#include "core/FpEnv.hpp"
#include "core/Hash.hpp"
#include "core/MathUtil.hpp"
#include "core/Quat.hpp"
#include "core/Rng.hpp"
#include "core/Vec3.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/ProvingGrounds.hpp"
#include "support/MathTestSupport.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <thread>
#include <tuple>
#include <vector>
#include <xmmintrin.h>

#ifndef KR_FIXTURE_DIR
#error "KR_FIXTURE_DIR is set by CMakeLists.txt for kr_tests: the tests/fixtures directory itself"
#endif

using namespace kr::sim;
using kr::core::fnv1a64;
using kr::core::kFnvOffset;
using kr::core::Quat;
using kr::core::Rng;
using kr::core::ScopedSimFpState;
using kr::core::Vec3;
using kr::test::kInf;
using kr::test::kNaN;

namespace {

// Round towards +infinity, every exception masked, denormals kept: what a GL driver may leave on the client's
// simulation thread (ADR-002 rule 4). Every MXCSR bit but the six sticky exception flags is a setting.
constexpr unsigned int kHostileMxcsr = 0x5F80;
constexpr unsigned int kControlBits = 0xFFC0;

// Puts MXCSR back when a case ends, however it ends.
class MxcsrRestorer {
  public:
    MxcsrRestorer() : saved_(_mm_getcsr()) {}
    ~MxcsrRestorer() { _mm_setcsr(saved_); }

    MxcsrRestorer(const MxcsrRestorer&) = delete;
    MxcsrRestorer& operator=(const MxcsrRestorer&) = delete;

  private:
    unsigned int saved_;
};

// ---- hashing results ---------------------------------------------------------------------------------------------

uint64_t mix(uint64_t h, uint32_t v)
{
    return fnv1a64(std::as_bytes(std::span{&v, 1}), h);
}

uint64_t mix(uint64_t h, float v)
{
    return mix(h, std::bit_cast<uint32_t>(v));
}

uint64_t mix(uint64_t h, Vec3 v)
{
    return mix(mix(mix(h, v.x), v.y), v.z);
}

// Every field of every stored hit, bit for bit. The entries past `count` are not results and are not hashed.
uint64_t mix(uint64_t h, const HitList& list)
{
    h = mix(mix(h, static_cast<uint32_t>(list.count)), static_cast<uint32_t>(list.overflow));
    for (int i = 0; i < list.count; ++i) {
        const QueryHit& hit = list.hits[static_cast<size_t>(i)];
        h = mix(mix(mix(h, hit.fraction), hit.body), hit.subShape);
        h = mix(mix(mix(h, hit.normal), hit.point), hit.depth);
    }
    return h;
}

std::string hex16(uint64_t value)
{
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string text(16, '0');
    for (int i = 15; i >= 0; --i, value >>= 4u) {
        text[static_cast<size_t>(i)] = kDigits[value & 0xFu];
    }
    return text;
}

// The fixture's lines are "name 16-hex-digits"; blank lines and lines that start with '#' are skipped.
std::map<std::string, std::string> readFixture(const std::string& path)
{
    std::ifstream in(path);
    REQUIRE_MESSAGE(in.is_open(), "cannot open the golden fixture " << path);
    std::map<std::string, std::string> values;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty() || line.front() == '#') {
            continue;
        }
        std::istringstream fields(line);
        std::string name;
        std::string hash;
        fields >> name >> hash;
        const bool wellFormed = !name.empty() && !hash.empty(); // doctest cannot decompose a && inside a macro
        REQUIRE_MESSAGE(wellFormed, "malformed fixture line: " << line);
        values[name] = hash;
    }
    return values;
}

// ---- the seeded queries --------------------------------------------------------------------------------------------

// A box of start positions over one feature of the proving grounds. The y range is chosen so that a chassis (radius
// 0.45) starting there is just above, or just touching, the feature: casts then hit it and overlaps often find it.
struct Region {
    const char* name;
    float x0, x1, y0, y1, z0, z1;
};

using namespace kr::sim::proving;

constexpr std::array kRegions = {
    Region{"control lane", kStripX0, kStripX1, 0.3f, 0.7f, -3.0f, 3.0f},
    Region{"seam strip", kStripX0, kStripX1, 0.3f, 0.7f, kSeamZ0, kSeamZ1},
    Region{"sliver strip", kStripX0, kStripX1, 0.3f, 0.7f, kSliverZ0, kSliverZ1},
    Region{"tile strip", kStripX0, kStripX1, 0.3f, 0.7f, kTileZ0, kTileZ1},
    Region{"ramp 15", kRampX0 - 2.0f, kRampX0 + 7.0f, 0.3f, 2.2f, kRampZ[0] - 4.0f, kRampZ[0] + 4.0f},
    Region{"ramp 25", kRampX0 - 2.0f, kRampX0 + 7.0f, 0.3f, 3.5f, kRampZ[1] - 4.0f, kRampZ[1] + 4.0f},
    Region{"ramp 35", kRampX0 - 2.0f, kRampX0 + 7.0f, 0.3f, 4.8f, kRampZ[2] - 4.0f, kRampZ[2] + 4.0f},
    Region{"bridge deck", kBridgeX0, kBridgeX1, 3.3f, 3.7f, kBridgeZ0 + 0.5f, kBridgeZ1 - 0.5f},
    Region{"bridge rail", kBridgeX0, kBridgeX1, 3.2f, 4.4f, kBridgeZ0 - 0.4f, kBridgeZ0 + 0.7f},
    Region{"under the bridge", kBridgeX0, kBridgeX1, 0.3f, 0.7f, kBridgeZ0, kBridgeZ1},
    Region{"ledge", kLedgeX0, kLedgeX1, 1.3f, 1.7f, kLedgeZ0, kLedgeZ1},
    Region{"long wall", kWallX0, kWallX1, 0.6f, 2.6f, kWallFaceZ + 0.3f, kWallFaceZ + 0.7f},
    Region{"segmented wall", kWallX0, kWallX1, 0.6f, 2.6f, kSegWallFaceZ + 0.3f, kSegWallFaceZ + 0.7f},
    Region{"mesh wall", kWallX0, kWallX1, 0.6f, 2.6f, kMeshWallFaceZ + 0.3f, kMeshWallFaceZ + 0.7f},
    Region{"dense patch", kDenseX0, kDenseX0 + kDenseSize, 0.3f, 0.7f, kDenseZ0, kDenseZ0 + kDenseSize},
    Region{"inside corner", kCornerX - 1.5f, kCornerX - 0.3f, 0.6f, 2.6f, kWallFaceZ + 0.3f, kWallFaceZ + 1.5f},
    Region{"open floor", kOpenX - 10.0f, kOpenX + 10.0f, 0.3f, 0.7f, -10.0f, 10.0f},
};

enum class Kind { Wheel, Chassis, Sphere };

struct Query {
    Kind kind = Kind::Wheel;
    float radius = 0.0f; // Sphere only
    Quat rot;
    Vec3 pos;
    Vec3 displacement; // casts only
    bool backFaces = false;
    size_t region = 0;
};

Quat axisAngle(Vec3 axis, float angle)
{
    float s = 0.0f;
    float c = 1.0f;
    kr::core::det::sinCos(0.5f * angle, s, c);
    return {axis.x * s, axis.y * s, axis.z * s, c};
}

// A random heading with a few degrees of pitch and roll, as a kart on rough ground has.
Quat randomPose(Rng& rng)
{
    const float yaw = rng.nextFloat01() * kr::core::kTwoPi;
    const float pitch = (rng.nextFloat01() - 0.5f) * 0.5f;
    const float roll = (rng.nextFloat01() - 0.5f) * 0.5f;
    return kr::core::normalized(axisAngle({0, 1, 0}, yaw) * axisAngle({1, 0, 0}, pitch) * axisAngle({0, 0, 1}, roll));
}

Vec3 randomIn(Rng& rng, const Region& r)
{
    const float x = kr::core::lerp(r.x0, r.x1, rng.nextFloat01());
    const float y = kr::core::lerp(r.y0, r.y1, rng.nextFloat01());
    const float z = kr::core::lerp(r.z0, r.z1, rng.nextFloat01());
    return {x, y, z};
}

constexpr std::array<float, 4> kSphereRadii = {0.15f, 0.30f, 0.45f, 0.60f};

// `count` casts of wheel, chassis and sphere shapes, one region after another, with a displacement of up to 2 m in any
// direction (mostly downwards) and every fifth with back faces. The same seed gives the same queries on every build.
std::vector<Query> makeCasts(int count)
{
    const ScopedSimFpState simState;
    Rng rng(0x6b72'7461'736bULL, 1);
    std::vector<Query> queries;
    for (int i = 0; i < count; ++i) {
        Query q;
        q.region = static_cast<size_t>(i) % kRegions.size();
        q.kind = static_cast<Kind>(i % 3);
        q.radius = kSphereRadii[static_cast<size_t>(i / 3) % kSphereRadii.size()];
        q.pos = randomIn(rng, kRegions[q.region]);
        q.rot = randomPose(rng);
        const float dx = (rng.nextFloat01() - 0.5f) * 4.0f;
        const float dy = rng.nextFloat01() * 2.5f - 2.0f;
        const float dz = (rng.nextFloat01() - 0.5f) * 4.0f;
        q.displacement = {dx, dy, dz};
        q.backFaces = i % 5 == 0;
        queries.push_back(q);
    }
    return queries;
}

// `count` overlap queries, a wheel or a chassis, over the same regions. The last one is the dense patch's shared corner
// with the chassis sunk 2 cm, where the overlap cap bites.
std::vector<Query> makeOverlaps(int count)
{
    const ScopedSimFpState simState;
    Rng rng(0x6f76'6572'6c70ULL, 3);
    std::vector<Query> queries;
    for (int i = 0; i + 1 < count; ++i) {
        Query q;
        q.region = static_cast<size_t>(i) % kRegions.size();
        q.kind = i % 2 == 0 ? Kind::Chassis : Kind::Wheel;
        // The lower half of the region, where a shape can touch the feature, and lower again for the smaller wheel.
        Region box = kRegions[q.region];
        box.y1 = box.y0 + 0.5f * (box.y1 - box.y0);
        q.pos = randomIn(rng, box);
        if (q.kind == Kind::Wheel) {
            q.pos.y -= 0.15f;
        }
        q.rot = randomPose(rng);
        q.backFaces = i % 7 == 0;
        queries.push_back(q);
    }
    Query corner;
    corner.kind = Kind::Chassis;
    corner.pos = {kDenseX0 + 0.5f * kDenseSize, 0.45f - 0.02f, kDenseZ0 + 0.5f * kDenseSize};
    queries.push_back(corner);
    return queries;
}

void runCast(const PhysicsWorld& world, const Query& q, HitList& out)
{
    if (q.kind == Kind::Sphere) {
        world.castSphere(q.radius, q.pos, q.displacement, out);
    } else {
        const QueryShape shape = q.kind == Kind::Wheel ? QueryShape::Wheel : QueryShape::Chassis;
        world.castShape(shape, q.rot, q.pos, q.displacement, q.backFaces, out);
    }
}

void runOverlap(const PhysicsWorld& world, const Query& q, HitList& out)
{
    world.collideShape(q.kind == Kind::Wheel ? QueryShape::Wheel : QueryShape::Chassis, q.rot, q.pos, q.backFaces, out);
}

struct Outcome {
    uint64_t hash = kFnvOffset;
    std::array<int, kRegions.size()> regionsWithHits{}; // queries of each region that found something
    std::set<uint32_t> bodies;                          // distinct bodies hit
    int overflowing = 0;                                // queries that dropped hits at the cap
};

// Runs every query, in order, and hashes every result. The caller holds a ScopedSimFpState.
Outcome runAll(const PhysicsWorld& world, std::span<const Query> queries, bool overlaps)
{
    Outcome o;
    HitList list;
    for (const Query& q : queries) {
        if (overlaps) {
            runOverlap(world, q, list);
        } else {
            runCast(world, q, list);
        }
        o.hash = mix(o.hash, list);
        if (list.count > 0) {
            ++o.regionsWithHits[q.region];
        }
        if (list.overflow > 0) {
            ++o.overflowing;
        }
        for (int i = 0; i < list.count; ++i) {
            o.bodies.insert(list.hits[static_cast<size_t>(i)].body);
        }
    }
    return o;
}

// The golden hash covers all 1,000 casts. The other cases compare worlds with each other, and under the sanitizers a
// world takes seconds to build and a query hundreds of microseconds, so there they run a prefix of the same sets.
constexpr int kGoldenCastCount = 1000;
#ifdef KR_SANITIZE
constexpr int kCastCount = 150;
constexpr int kOverlapCount = 50;
constexpr size_t kMinBodiesHit = 25;
#else
constexpr int kCastCount = 1000;
constexpr int kOverlapCount = 200;
constexpr size_t kMinBodiesHit = 60;
#endif

// The one world for the cases that only ask questions of it, built on first use. The cases that count what happens to
// a world (its raw arrival order, its thread violations) or build it in a special state make their own.
const PhysicsWorld& sharedWorld()
{
    static const PhysicsWorld world(provingGrounds(), HandlingDef{});
    return world;
}

// The sort key of a cast hit, and of a stored overlap.
bool keyLess(const QueryHit& a, const QueryHit& b)
{
    return std::tie(a.fraction, a.body, a.subShape) < std::tie(b.fraction, b.body, b.subShape);
}

bool bodyLess(const QueryHit& a, const QueryHit& b)
{
    return std::tie(a.body, a.subShape) < std::tie(b.body, b.subShape);
}

} // namespace

TEST_SUITE("sim/world") {
TEST_CASE("proving grounds builds 177 bodies in a fixed order")
{
    const ScopedSimFpState simState;
    const PhysicsWorld& a = sharedWorld();
    const PhysicsWorld b(provingGrounds(), HandlingDef{});
    CHECK(a.bodyCount() == 177);
    CHECK(b.bodyCount() == 177);

    const std::vector<Query> casts = makeCasts(kCastCount);
    const Outcome ra = runAll(a, casts, false);
    const Outcome rb = runAll(b, casts, false);
    CHECK(ra.hash == rb.hash);

    // The queries reach every feature, and not by one lucky body: a cast set that touched a few bodies would make the
    // determinism checks vacuous.
    for (size_t r = 0; r < kRegions.size(); ++r) {
        INFO("region " << kRegions[r].name);
        CHECK(ra.regionsWithHits[r] > 0);
    }
    CHECK(ra.bodies.size() >= kMinBodiesHit);
    CHECK(*ra.bodies.begin() > 0); // a BodyID is never 0: it is index + sequence number
}

TEST_CASE("casts are sorted by total order")
{
    const ScopedSimFpState simState;
    const PhysicsWorld& world = sharedWorld();
    HitList out;
    // A capsule 0.15 m above the 0.25 m seam strip, cast 1 m down: every triangle it touches is hit at one fraction.
    world.castShape(QueryShape::Chassis, Quat{}, {40.0f, 0.6f, 20.0f}, {0.0f, -1.0f, 0.0f}, false, out);
    REQUIRE(out.count >= 2);
    for (int i = 1; i < out.count; ++i) {
        INFO("hit " << i);
        CHECK(keyLess(out.hits[static_cast<size_t>(i - 1)], out.hits[static_cast<size_t>(i)]));
    }
    // The triangles lie in one plane, so their fractions agree to rounding: the (body, subShape) tie-breaks matter.
    CHECK(out.hits[1].fraction - out.hits[0].fraction < 1.0e-4f);
}

TEST_CASE("broadphase order never reaches results")
{
    const ScopedSimFpState simState;
    const PhysicsWorld plain(provingGrounds(), HandlingDef{});
    const PhysicsWorld perturbed(provingGrounds(), HandlingDef{}, WorldBuildOptions{.perturbBroadPhase = true});
    CHECK(perturbed.bodyCount() == 177); // the decoys are gone again, and the arena's BodyIDs are the same

    const std::vector<Query> casts = makeCasts(kCastCount);
    const std::vector<Query> overlaps = makeOverlaps(kOverlapCount);
    const Outcome castsPlain = runAll(plain, casts, false);
    const Outcome castsPerturbed = runAll(perturbed, casts, false);
    const Outcome overlapsPlain = runAll(plain, overlaps, true);
    const Outcome overlapsPerturbed = runAll(perturbed, overlaps, true);
    CHECK(castsPlain.hash == castsPerturbed.hash);
    CHECK(overlapsPlain.hash == overlapsPerturbed.hash);
    CHECK(overlapsPlain.overflowing > 0); // the dense patch is in the set

    // Without this the check above could pass because the two trees visit bodies in the same order anyway.
    CHECK(plain.rawArrivalOrderHash() != perturbed.rawArrivalOrderHash());

    // A third tree: the bodies as they were inserted, never optimised.
    const PhysicsWorld unoptimised(provingGrounds(), HandlingDef{}, WorldBuildOptions{.optimizeBroadPhase = false});
    CHECK(runAll(unoptimised, casts, false).hash == castsPlain.hash);
    CHECK(runAll(unoptimised, overlaps, true).hash == overlapsPlain.hash);
}

TEST_CASE("the overlap cap keeps the deepest")
{
    // 100 synthetic hits with 10 distinct depths, so that most depths tie and the (body, subShape) tie-break decides.
    std::vector<QueryHit> all;
    for (uint32_t i = 0; i < 100; ++i) {
        QueryHit h;
        h.body = 1 + (i * 37) % 13;
        h.subShape = i;
        h.depth = 0.001f * static_cast<float>((i * 7) % 10);
        all.push_back(h);
    }

    // The rule, written as plainly as possible: deepest first, then lower body, then lower subShape; keep 48; store by
    // (body, subShape).
    std::vector<QueryHit> expected = all;
    std::ranges::sort(expected, [](const QueryHit& a, const QueryHit& b) {
        if (a.depth != b.depth) {
            return a.depth > b.depth;
        }
        return bodyLess(a, b);
    });
    expected.resize(48);
    std::ranges::sort(expected, bodyLess);

    HitList out;
    keepDeepestSorted(all, out);
    REQUIRE(out.count == 48);
    CHECK(out.overflow == 52);
    for (int i = 0; i < out.count; ++i) {
        INFO("slot " << i);
        const QueryHit& got = out.hits[static_cast<size_t>(i)];
        const QueryHit& want = expected[static_cast<size_t>(i)];
        CHECK(got.body == want.body);
        CHECK(got.subShape == want.subShape);
        CHECK(got.depth == want.depth);
    }

    // The input order does not matter: the same hits reversed, and interleaved, select the same 48.
    std::vector<QueryHit> reversed(all.rbegin(), all.rend());
    HitList fromReversed;
    keepDeepestSorted(reversed, fromReversed);
    CHECK(mix(kFnvOffset, fromReversed) == mix(kFnvOffset, out));

    // Fewer than 48 are all kept, still stored by (body, subShape).
    HitList few;
    keepDeepestSorted(std::span<const QueryHit>(all).first(5), few);
    CHECK(few.count == 5);
    CHECK(few.overflow == 0);
    CHECK(std::is_sorted(few.hits.begin(), few.hits.begin() + few.count, bodyLess));

    // A chassis sunk 2 cm at the dense patch's shared corner touches far more than 48 triangles of 4 bodies.
    const ScopedSimFpState simState;
    const PhysicsWorld& world = sharedWorld();
    HitList corner;
    world.collideShape(QueryShape::Chassis, Quat{}, {kDenseX0 + 0.5f * kDenseSize, 0.43f, kDenseZ0 + 0.5f * kDenseSize},
                       false, corner);
    CHECK(corner.count == 48);
    CHECK(corner.overflow > 0);
    CHECK(std::is_sorted(corner.hits.begin(), corner.hits.begin() + corner.count, bodyLess));
    std::set<uint32_t> bodies;
    for (int i = 0; i < corner.count; ++i) {
        bodies.insert(corner.hits[static_cast<size_t>(i)].body);
    }
    CHECK(bodies.size() >= 2);
}

TEST_CASE("worlds on two threads agree")
{
    const std::vector<Query> casts = makeCasts(kCastCount);
    const std::vector<Query> overlaps = makeOverlaps(kOverlapCount);

    // Two sphere radii the owning thread asks for, so that its world caches them, and one it never does.
    constexpr std::array<float, 3> kRadii = {0.25f, 0.4f, 0.37f};
    constexpr size_t kOwnerRadii = 2;
    const Vec3 sphereFrom{40.0f, 0.5f, 20.0f};
    const Vec3 down{0.0f, -1.0f, 0.0f};

    struct Result {
        std::unique_ptr<PhysicsWorld> world;
        uint64_t castHash = 0;
        uint64_t overlapHash = 0;
        std::array<uint64_t, kOwnerRadii> sphereHash{};
    };
    std::array<Result, 2> results;
    std::vector<std::thread> threads;
    for (Result& r : results) {
        threads.emplace_back([&r, &casts, &overlaps, &sphereFrom, &down, &kRadii] {
            // A new thread does not reliably start in the simulation's floating-point state (it inherits its
            // creator's on Linux and starts at 0x1F80 on Windows), so it opens its own.
            const ScopedSimFpState simState;
            r.world = std::make_unique<PhysicsWorld>(provingGrounds(), HandlingDef{});
            r.castHash = runAll(*r.world, casts, false).hash;
            r.overlapHash = runAll(*r.world, overlaps, true).hash;
            for (size_t i = 0; i < kOwnerRadii; ++i) {
                HitList hits;
                r.world->castSphere(kRadii[i], sphereFrom, down, hits);
                r.sphereHash[i] = mix(kFnvOffset, hits);
            }
        });
    }
    for (std::thread& t : threads) {
        t.join();
    }
    REQUIRE(results[0].world != nullptr);
    REQUIRE(results[1].world != nullptr);
    CHECK(results[0].castHash == results[1].castHash);
    CHECK(results[0].overlapHash == results[1].overlapHash);
    CHECK(results[0].world->ownerThreadViolations() == 0);
    CHECK(results[1].world->ownerThreadViolations() == 0);

    // The same results on this thread, from the shared world.
    const ScopedSimFpState simState;
    const PhysicsWorld& mine = sharedWorld();
    CHECK(runAll(mine, casts, false).hash == results[0].castHash);
    CHECK(runAll(mine, overlaps, true).hash == results[0].overlapHash);

    // A world belongs to the thread that built it: one query from this thread is counted, and the other world is not.
    HitList out;
    results[0].world->castShape(QueryShape::Wheel, Quat{}, {0.0f, 1.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, false, out);
    CHECK(results[0].world->ownerThreadViolations() == 1);
    CHECK(results[1].world->ownerThreadViolations() == 0);
    CHECK(out.count > 0); // counted, not refused: the query itself still answers

    // castSphere from this thread, which does not own the world: the two radii its owner cached and one it did not.
    // This thread gets no cache, so each cast makes its own sphere, and the hits are still bit for bit the owner's.
    // Every call is counted, the cached radii and the new one alike.
    for (size_t i = 0; i < kRadii.size(); ++i) {
        HitList theirs;
        HitList reference;
        results[0].world->castSphere(kRadii[i], sphereFrom, down, theirs);
        mine.castSphere(kRadii[i], sphereFrom, down, reference);
        INFO("radius " << kRadii[i]);
        REQUIRE(reference.count > 0);
        CHECK(mix(kFnvOffset, theirs) == mix(kFnvOffset, reference));
        if (i < kOwnerRadii) {
            CHECK(mix(kFnvOffset, theirs) == results[0].sphereHash[i]);
        }
        CHECK(results[0].world->ownerThreadViolations() == 2 + i);
    }
    CHECK(results[1].world->ownerThreadViolations() == 0);
    CHECK(mine.ownerThreadViolations() == 0);
}

TEST_CASE("world build ignores the caller's MXCSR")
{
    const std::vector<Query> casts = makeCasts(kCastCount);
    const std::vector<Query> overlaps = makeOverlaps(kOverlapCount);
    uint64_t castHash = 0;
    uint64_t overlapHash = 0;
    {
        const ScopedSimFpState simState;
        const PhysicsWorld& reference = sharedWorld();
        castHash = runAll(reference, casts, false).hash;
        overlapHash = runAll(reference, overlaps, true).hash;
    }

    const MxcsrRestorer restore;
    _mm_setcsr(kHostileMxcsr);
    // The arena data and the world are both built in the hostile state.
    const PhysicsWorld hostile(provingGrounds(), HandlingDef{});
    CHECK((_mm_getcsr() & kControlBits) == kHostileMxcsr); // the caller's state is back

    {
        const ScopedSimFpState simState;
        CHECK(runAll(hostile, casts, false).hash == castHash);
        CHECK(runAll(hostile, overlaps, true).hash == overlapHash);
    }
    CHECK(hostile.bodyCount() == 177);
    CHECK((_mm_getcsr() & kControlBits) == kHostileMxcsr);
}

TEST_CASE("a probe starting inside geometry reports fraction 0")
{
    const ScopedSimFpState simState;
    const PhysicsWorld& world = sharedWorld();
    // The railing on the bridge's -z edge: x 20..100, y 3..4, z -43..-42.8, on a deck whose top is at y 3. The wheel
    // has radius 0.3 and is cast 0.95 m down, as a kart's wheel probe is.
    const Vec3 down{0.0f, -0.95f, 0.0f};
    const float railMidZ = kBridgeZ0 + 0.5f * kRailThick;

    // The two bodies, found by casting onto each from above, where nothing else is in the way.
    HitList found;
    world.castShape(QueryShape::Wheel, Quat{}, {60.0f, 6.0f, railMidZ}, {0.0f, -3.0f, 0.0f}, false, found);
    REQUIRE(found.count >= 1);
    const uint32_t rail = found.hits[0].body;
    world.castShape(QueryShape::Wheel, Quat{}, {60.0f, 6.0f, -40.0f}, {0.0f, -3.0f, 0.0f}, false, found);
    REQUIRE(found.count >= 1);
    const uint32_t deck = found.hits[0].body;
    REQUIRE(rail != deck);

    for (const bool backFaces : {false, true}) {
        INFO("backFaces " << backFaces);
        HitList out;

        // On top of the rail: the wheel overlaps its top face by 0.1 m. The hit is at fraction 0 with the normal up,
        // which is the hit that threw S1's kart into a 102 degree roll until the probe rule skipped it.
        world.castShape(QueryShape::Wheel, Quat{}, {60.0f, 4.2f, railMidZ}, down, backFaces, out);
        REQUIRE(out.count >= 1);
        CHECK(out.hits[0].body == rail);
        CHECK(out.hits[0].fraction == 0.0f);
        CHECK(out.hits[0].normal.y > 0.2f);
        CHECK(out.hits[0].depth == doctest::Approx(0.1f).epsilon(0.05));

        // At ride height, 0.1 m beside the rail's face and over the deck: the rail overlaps the wheel by 0.2 m, with a
        // sideways normal, and the first hit after it is the deck, 0.2 m below the wheel's bottom.
        world.castShape(QueryShape::Wheel, Quat{}, {60.0f, 3.5f, kBridgeZ0 + 0.3f}, down, backFaces, out);
        REQUIRE(out.count >= 2);
        CHECK(out.hits[0].body == rail);
        CHECK(out.hits[0].fraction == 0.0f);
        CHECK(out.hits[0].depth == doctest::Approx(0.2f).epsilon(0.05));
        CHECK(out.hits[0].normal.z == doctest::Approx(1.0f));
        const auto after = std::ranges::find_if(out.hits.begin(), out.hits.begin() + out.count,
                                                [](const QueryHit& h) { return h.fraction > 0.0f; });
        REQUIRE(after != out.hits.begin() + out.count);
        CHECK(after->body == deck);
        CHECK(after->fraction == doctest::Approx(0.2f / 0.95f).epsilon(0.02));
    }
}

TEST_CASE("zero displacement and non-finite input are defined")
{
    const ScopedSimFpState simState;
    const PhysicsWorld& world = sharedWorld();
    const Vec3 still{0.0f, 0.0f, 0.0f};
    const Vec3 down{0.0f, -1.0f, 0.0f};
    HitList out;

    // Resting on the floor, and not moving: the overlap is found, at fraction 0. Clear of everything: nothing.
    world.castShape(QueryShape::Chassis, Quat{}, {kOpenX, 0.43f, 0.0f}, still, false, out);
    REQUIRE(out.count >= 1);
    CHECK(out.hits[0].fraction == 0.0f);
    world.castShape(QueryShape::Chassis, Quat{}, {kOpenX, 5.0f, 0.0f}, still, false, out);
    CHECK(out.count == 0);
    world.castSphere(0.3f, {kOpenX, 5.0f, 0.0f}, still, out);
    CHECK(out.count == 0);

    // A NaN or infinity anywhere in the question gives no hits, and Jolt never sees it.
    for (const Vec3 v : {Vec3{kNaN, 1.0f, 0.0f}, Vec3{kInf, 1.0f, 0.0f}}) {
        const Vec3 above{kOpenX, 1.0f, 0.0f};
        world.castShape(QueryShape::Wheel, Quat{}, v, down, false, out);
        CHECK(out.count == 0);
        world.castShape(QueryShape::Wheel, Quat{}, above, v, false, out);
        CHECK(out.count == 0);
        world.castShape(QueryShape::Wheel, Quat{v.x, 0.0f, 0.0f, 1.0f}, above, down, false, out);
        CHECK(out.count == 0);
        world.collideShape(QueryShape::Chassis, Quat{}, v, false, out);
        CHECK(out.count == 0);
        CHECK(world.chassisPenetration(Quat{}, v) == 0.0f);
        world.castSphere(0.3f, v, down, out);
        CHECK(out.count == 0);
    }
    world.castSphere(kNaN, {kOpenX, 1.0f, 0.0f}, down, out);
    CHECK(out.count == 0);
}

TEST_CASE("castSphere agrees with the wheel cast and copes with more than 8 radii")
{
    const ScopedSimFpState simState;
    const HandlingDef handling;
    const PhysicsWorld& world = sharedWorld();
    const Vec3 from{40.0f, 0.5f, 20.0f};
    const Vec3 down{0.0f, -1.0f, 0.0f};

    HitList viaShape;
    HitList viaSphere;
    world.castShape(QueryShape::Wheel, Quat{}, from, down, false, viaShape);
    world.castSphere(handling.wheelRadius, from, down, viaSphere);
    REQUIRE(viaShape.count >= 1);
    CHECK(mix(kFnvOffset, viaShape) == mix(kFnvOffset, viaSphere));

    // 12 distinct radii, each asked twice: the first 8 are cached and the rest are not, and either way the answer is
    // the same each time.
    for (int i = 0; i < 12; ++i) {
        const float radius = 0.1f + 0.05f * static_cast<float>(i);
        HitList a;
        HitList b;
        world.castSphere(radius, from, down, a);
        world.castSphere(radius, from, down, b);
        INFO("radius " << radius);
        CHECK(a.count > 0);
        CHECK(mix(kFnvOffset, a) == mix(kFnvOffset, b));
    }
    CHECK(world.ownerThreadViolations() == 0);
}

TEST_CASE("chassisPenetration is the deepest overlap")
{
    const ScopedSimFpState simState;
    const PhysicsWorld& world = sharedWorld();
    const Vec3 open{kOpenX, 0.0f, 0.0f};
    // The capsule's lowest point is its radius (0.45) below its centre.
    CHECK(world.chassisPenetration(Quat{}, open + Vec3{0.0f, 0.46f, 0.0f}) == 0.0f);
    CHECK(world.chassisPenetration(Quat{}, open + Vec3{0.0f, 0.43f, 0.0f}) == doctest::Approx(0.02f).epsilon(0.1));
    CHECK(world.chassisPenetration(Quat{}, open + Vec3{0.0f, 0.40f, 0.0f}) == doctest::Approx(0.05f).epsilon(0.1));
}

TEST_CASE("a chassis sunk 1 cm into the seam strip finds only the triangles under it, with the floor's normal")
{
    const ScopedSimFpState simState;
    const PhysicsWorld& world = sharedWorld();
    // 80 x 80 poses over the strip's fine triangles (a quarter of a metre across, one flat MeshShape), the chassis 1 cm
    // into the floor at a heading of its own. The grid steps are not multiples of the triangle size, so the poses meet
    // the triangle edges at every offset, and the margin keeps the whole 2 m chassis over the strip. The sanitizer
    // builds use 40 x 40 poses (a query costs them about 2 ms): the figures below are for the full grid, and the
    // bounds hold for both.
    //
    // Two mistakes the overlap list must not make. It must not list the contacts that a flat floor's internal edges and
    // vertices make: that is what the internal-edge removal drops (without it a query finds 20.7 hits on average here,
    // with it 11.3). And it must not report an internal edge's normal instead of the floor's: Jolt's active-edge
    // filter keeps those out (switched off, 12,823 of the 132,541 hits are more than 1.5% off vertical). The sweep and
    // the scenarios act only on the deepest contact, so neither mistake shows in them.
#ifdef KR_SANITIZE
    constexpr int kSide = 40;
#else
    constexpr int kSide = 80;
#endif
    constexpr float kSinkM = 0.01f;
    constexpr double kMaxMeanHits = 16.0;
    constexpr float kMinNormalY = 0.985f; // 1.5% off vertical
    // The sweep leaves an overlap shallower than this alone (ChassisSweep.cpp's kPenTolerance), so only deeper hits are
    // held to the floor's normal: 2 of the 72,565 hits are grazes 0.7 mm deep, with a normal 2% off vertical.
    constexpr float kPenTolerance = 0.001f;

    Rng rng(0x7365'616d'7374ULL, 5);
    int queriesWithHits = 0;
    int64_t hits = 0;
    int tiltedHits = 0;
    float lowestNormalY = 1.0f;
    for (int i = 0; i < kSide; ++i) {
        for (int j = 0; j < kSide; ++j) {
            const float x = kStripX0 + 20.0f + 0.37f * static_cast<float>(i);
            const float z = kSeamZ0 + 1.2f + (kSeamZ1 - kSeamZ0 - 2.4f) * static_cast<float>(j) / (kSide - 1);
            const Quat rot = axisAngle({0, 1, 0}, kr::core::kTwoPi * rng.nextFloat01());
            HitList list;
            world.collideShape(QueryShape::Chassis, rot, {x, 0.45f - kSinkM, z}, false, list);
            queriesWithHits += list.count > 0 ? 1 : 0;
            hits += list.count;
            for (int k = 0; k < list.count; ++k) {
                const QueryHit& hit = list.hits[static_cast<size_t>(k)];
                if (hit.depth > kPenTolerance) {
                    lowestNormalY = std::min(lowestNormalY, hit.normal.y);
                    tiltedHits += hit.normal.y < kMinNormalY ? 1 : 0;
                }
            }
        }
    }
    INFO("mean hits per query " << static_cast<double>(hits) / (kSide * kSide) << ", lowest normal.y "
                                << lowestNormalY);
    CHECK(queriesWithHits == kSide * kSide); // every pose really is in the floor
    CHECK(static_cast<double>(hits) <= kMaxMeanHits * kSide * kSide);
    CHECK(tiltedHits == 0);
}

TEST_CASE("the spawn table is carried forward")
{
    const ArenaDef arena = provingGrounds();
    // S1's open-site grid, written out again here: two rows of four, 6 m by 12 m, yaw 0.8 per seat.
    for (int seat = 0; seat < kMaxKarts; ++seat) {
        INFO("seat " << seat);
        const SpawnPoint& s = arena.spawns[static_cast<size_t>(seat)];
        CHECK(s.ground.x == -120.0f - 9.0f + 6.0f * static_cast<float>(seat % 4));
        CHECK(s.ground.y == 0.0f);
        CHECK(s.ground.z == -6.0f + 12.0f * static_cast<float>(seat / 4));
        CHECK(s.yawRad == 0.8f * static_cast<float>(seat));
    }
    for (size_t i = 0; i < arena.spawns.size(); ++i) {
        for (size_t j = i + 1; j < arena.spawns.size(); ++j) {
            const Vec3 d = arena.spawns[i].ground - arena.spawns[j].ground;
            INFO("seats " << i << " and " << j);
            CHECK(kr::core::length(d) >= 5.0f);
        }
    }

    // The world carries the arena's table along, for the kill-height respawns.
    const PhysicsWorld& world = sharedWorld();
    for (size_t i = 0; i < arena.spawns.size(); ++i) {
        CHECK(world.spawns()[i].ground == arena.spawns[i].ground);
        CHECK(world.spawns()[i].yawRad == arena.spawns[i].yawRad);
    }
}

TEST_CASE("query golden (tracked)")
{
    const ScopedSimFpState simState;
    const PhysicsWorld& world = sharedWorld();
    const std::vector<Query> casts = makeCasts(kGoldenCastCount);
    const std::string computed = hex16(runAll(world, casts, false).hash);
    // Shown when the hash differs, in the fixture's own format. After a deliberate change to the arena, the shapes or
    // the query settings, paste it into the fixture.
    INFO("computed here, in the fixture's format:\ncasts " << computed);

    const auto expected = readFixture(std::string(KR_FIXTURE_DIR) + "/proving-grounds-queries.txt");
    const auto found = expected.find("casts");
    REQUIRE_MESSAGE(found != expected.end(), "the fixture has no line for casts");
#ifdef _WIN32
    // Tracked, not gated (ADR-002): Windows under Wine reports a difference from the Linux-generated value.
    WARN_MESSAGE(found->second == computed,
                 "TRACKED linux-vs-wine query hash: expected " << found->second << ", got " << computed);
#else
    CHECK(found->second == computed);
#endif
}
} // TEST_SUITE("sim/world")
