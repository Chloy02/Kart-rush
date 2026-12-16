// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The arena as Jolt static bodies and the sorted queries (M1 Task 2). Everything Jolt-specific lives here and in
// JoltRuntime.cpp. The queries follow spike S1's arena.cpp: casts use the shrunken shape with the deepest point and
// the active edges along the movement, overlaps remove internal edges and use active edges only.
#include "sim/world/PhysicsWorld.hpp"

#include "core/DetMath.hpp"
#include "core/FpEnv.hpp"
#include "core/Hash.hpp"
#include "core/Log.hpp"
#include "core/MathUtil.hpp"
#include "sim/match/MatchState.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <Jolt/Jolt.h>
#include <Jolt/Geometry/IndexedTriangle.h>
#include <Jolt/Geometry/RayAABox.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseQuery.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollector.h>
#include <Jolt/Physics/Collision/InternalEdgeRemovingCollector.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/TransformedShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <span>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace kr::sim {

// Defined in JoltRuntime.cpp, with no header: nothing outside kr_sim may reach Jolt's set-up.
void ensureJoltRuntime();

namespace {

// One object layer and one broadphase layer: the world is static and every query meets every body.
constexpr JPH::ObjectLayer kLayerStatic = 0;
constexpr unsigned int kMaxBodies = 1024; // the arena's bodies, and the decoys of a perturbed build
constexpr int kSphereCacheSize = 8;
// m: how far beyond the swept box mayTouchBodies still looks. The queries it stands in for compute their own boxes,
// at the end pose too, so theirs differ from its box by rounding, which at the arena's scale is well under 0.1 mm.
// The margin is absolute, and so is kRegionPad's. They also cover Jolt's cast running on to 1 + FLT_EPSILON of the
// move, an overshoot of FLT_EPSILON x |move| that reaches 1 cm only for a move of about 80 km: a kart moves under 2 m
// a tick, so levers 1 and 2 stay exact for every move the simulation makes.
constexpr float kMayTouchMargin = 0.01f;

// The broadphase's answer to "is any body here?": the first body found ends the walk.
class AnyBodyCollector final : public JPH::CollideShapeBodyCollector {
  public:
    void AddHit(const JPH::BodyID&) override
    {
        found = true;
        ForceEarlyOut();
    }
    bool found = false;
};

// ADR-003's second cost lever (Task 23): a kart's queries in one tick, and in the next few, ask the broadphase about
// the same few metres, so the bodies there are gathered once into a region and each query then tests only those. A
// query is served by a region only if the region's box holds the query's own broadphase box grown by kRegionPad, so the
// region holds every body the broadphase would have found for it.
constexpr int kRegionBodies = 16;    // a region near more bodies than this is not kept, and its queries go the long way
constexpr int kRegions = 16;         // two per kart
constexpr float kRegionReach = 2.5f; // m: how far a region reaches beyond the query box it was gathered for
constexpr float kRegionPad = 0.01f;  // m: rounding headroom, as kMayTouchMargin

// The bodies whose boxes meet `box`, in the order the broadphase's tree walk handed them over.
struct BodyRegion {
    JPH::AABox box;
    std::array<JPH::BodyID, kRegionBodies> bodies{};
    int count = 0;
    uint64_t lastUse = 0; // 0: empty
};

class RegionCollector final : public JPH::CollideShapeBodyCollector {
  public:
    explicit RegionCollector(BodyRegion& region) : region_(region) {}
    void AddHit(const JPH::BodyID& id) override
    {
        if (region_.count == kRegionBodies) {
            full = true;
            ForceEarlyOut();
            return;
        }
        region_.bodies[static_cast<size_t>(region_.count++)] = id;
    }
    bool full = false;

  private:
    BodyRegion& region_;
};

class SingleBroadPhaseLayer final : public JPH::BroadPhaseLayerInterface {
  public:
    JPH::uint GetNumBroadPhaseLayers() const override { return 1; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer) const override { return JPH::BroadPhaseLayer(0); }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer) const override { return "static"; }
#endif
};

class AllObjectsVsBroadPhase final : public JPH::ObjectVsBroadPhaseLayerFilter {
  public:
    bool ShouldCollide(JPH::ObjectLayer, JPH::BroadPhaseLayer) const override { return true; }
};

class AllObjectsVsObjects final : public JPH::ObjectLayerPairFilter {
  public:
    bool ShouldCollide(JPH::ObjectLayer, JPH::ObjectLayer) const override { return true; }
};

[[noreturn]] void fatal(const char* what)
{
    // The arena is shipped data, so a body that will not build is a defect, not a condition to carry on through: a
    // world with a body missing would answer differently from every other peer's.
    KR_LOG_ERROR("PhysicsWorld: %s", what);
    std::abort();
}

JPH::Vec3 toJolt(core::Vec3 v)
{
    return JPH::Vec3(v.x, v.y, v.z);
}

core::Vec3 fromJolt(JPH::Vec3 v)
{
    return {v.GetX(), v.GetY(), v.GetZ()};
}

bool isFinite(core::Vec3 v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool isFinite(core::Quat q)
{
    return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w);
}

// ---- sorted, capped hit lists --------------------------------------------------------------------------------------

// A cast's total order: (fraction, body, subShape).
bool castKeyLess(const QueryHit& a, const QueryHit& b)
{
    if (a.fraction != b.fraction) {
        return a.fraction < b.fraction;
    }
    if (a.body != b.body) {
        return a.body < b.body;
    }
    return a.subShape < b.subShape;
}

// An overlap's selection order: deeper first, then lower body, then lower subShape.
bool deeperFirst(const QueryHit& a, const QueryHit& b)
{
    if (a.depth != b.depth) {
        return a.depth > b.depth;
    }
    if (a.body != b.body) {
        return a.body < b.body;
    }
    return a.subShape < b.subShape;
}

bool bodyThenSubShapeLess(const QueryHit& a, const QueryHit& b)
{
    return a.body != b.body ? a.body < b.body : a.subShape < b.subShape;
}

// Inserts `hit` into the list, which stays sorted by `less` and holds at most kMaxQueryHits. When it is full, the hit
// that sorts last is dropped, whether that is the new one or the last one held, and counted: which hits survive
// depends only on the keys, not on the order they arrive in.
template <typename Less> void insertCapped(HitList& list, const QueryHit& hit, Less less)
{
    int size = list.count;
    if (size == kMaxQueryHits) {
        ++list.overflow;
        if (!less(hit, list.hits[kMaxQueryHits - 1])) {
            return;
        }
        --size;
    }
    int at = size;
    while (at > 0 && less(hit, list.hits[static_cast<size_t>(at - 1)])) {
        list.hits[static_cast<size_t>(at)] = list.hits[static_cast<size_t>(at - 1)];
        --at;
    }
    list.hits[static_cast<size_t>(at)] = hit;
    list.count = size + 1;
}

void clear(HitList& list)
{
    list.count = 0;
    list.overflow = 0;
}

// The arena-to-shape normal of a penetration axis, which Jolt gives from the query shape towards the arena. A zero
// axis (a degenerate contact) has no direction; "up" is as good as any and is the same on every peer.
core::Vec3 normalTowardsShape(JPH::Vec3 axis)
{
    const core::Vec3 a = fromJolt(axis);
    const float len = core::length(a);
    return len > 1.0e-12f ? -a / len : core::Vec3{0.0f, 1.0f, 0.0f};
}

// Notes the arrival order of Jolt's hits (diagnostics only: nothing downstream reads it).
void noteArrival(uint64_t* rawHash, uint32_t body, uint32_t subShape)
{
    if (rawHash != nullptr) {
        const uint32_t key[2] = {body, subShape};
        *rawHash = core::fnv1a64(std::as_bytes(std::span{key}), *rawHash);
    }
}

class SortedCastCollector final : public JPH::CastShapeCollector {
  public:
    SortedCastCollector(HitList& out, uint64_t* rawHash) : out_(out), rawHash_(rawHash) {}

    void AddHit(const JPH::ShapeCastResult& r) override
    {
        QueryHit hit;
        hit.fraction = r.mFraction;
        hit.body = r.mBodyID2.GetIndexAndSequenceNumber();
        hit.subShape = r.mSubShapeID2.GetValue();
        hit.normal = normalTowardsShape(r.mPenetrationAxis);
        hit.point = fromJolt(r.mContactPointOn2);
        hit.depth = r.mPenetrationDepth;
        noteArrival(rawHash_, hit.body, hit.subShape);
        insertCapped(out_, hit, castKeyLess);
    }

  private:
    HitList& out_;
    uint64_t* rawHash_;
};

class DeepestOverlapCollector final : public JPH::CollideShapeCollector {
  public:
    DeepestOverlapCollector(HitList& out, uint64_t* rawHash) : out_(out), rawHash_(rawHash) {}

    void AddHit(const JPH::CollideShapeResult& r) override
    {
        QueryHit hit;
        hit.body = r.mBodyID2.GetIndexAndSequenceNumber();
        hit.subShape = r.mSubShapeID2.GetValue();
        hit.normal = normalTowardsShape(r.mPenetrationAxis);
        hit.point = fromJolt(r.mContactPointOn2);
        hit.depth = r.mPenetrationDepth;
        noteArrival(rawHash_, hit.body, hit.subShape);
        insertCapped(out_, hit, deeperFirst);
    }

    // The 48 deepest are held deepest first; the caller wants them by (body, subShape).
    void finish() const { std::sort(out_.hits.begin(), out_.hits.begin() + out_.count, bodyThenSubShapeLess); }

  private:
    HitList& out_;
    uint64_t* rawHash_;
};

// ---- arena parts to Jolt shapes ------------------------------------------------------------------------------------

// S1's LCG, for the jittered grids. It is arena build only, never sim state.
struct Lcg {
    uint32_t state;
    float next01()
    {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(state >> 8) * (1.0f / 16777216.0f);
    }
};

// S1's dense patch: +-1.5 cm of hash noise on a vertex's height, from its world position, so that the bodies the patch
// is split over agree on their shared edge. The patch's own border stays flat.
float densePatchNoise(float x, float z)
{
    using namespace proving;
    const float lx = x - kDenseX0;
    const float lz = z - kDenseZ0;
    if (lx <= 1e-3f || lz <= 1e-3f || lx >= kDenseSize - 1e-3f || lz >= kDenseSize - 1e-3f) {
        return 0.0f;
    }
    const auto cellX = static_cast<uint32_t>(static_cast<int32_t>(lx / kDenseCell + 0.5f));
    const auto cellZ = static_cast<uint32_t>(static_cast<int32_t>(lz / kDenseCell + 0.5f));
    uint32_t h = (cellX * 73856093u) ^ (cellZ * 19349663u);
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return (static_cast<float>(h & 0xFFFFu) / 65535.0f - 0.5f) * 0.03f;
}

// ADR-003's third cost lever (Task 23): an area of the arena where a wheel probe can meet one horizontal plane and
// nothing else of its body, so castWheelProbe may answer it as a sphere meeting a plane. Most of a probe's cost is
// Jolt's GJK cast against every triangle of the mesh-tree leaves it touches, nearly all of them missed.
struct FlatArea {
    uint32_t body = 0;       // the BodyID's index and sequence number, as QueryHit::body
    float x0, z0, x1, z1, y; // the area in the ground plane, and the plane's height as Jolt stores its vertices
    std::vector<Rect> holes; // grown by a cell, since a hole leaves open every cell whose centre it holds

    // Whether the ground rectangle lies inside the area, clear of its holes.
    [[nodiscard]] bool holds(const Rect& r) const
    {
        return r.x0 >= x0 && r.x1 <= x1 && r.z0 >= z0 && r.z1 <= z1 && std::ranges::none_of(holes, [&r](const Rect& h) {
                   return r.x1 > h.x0 && r.x0 < h.x1 && r.z1 > h.z0 && r.z0 < h.z1;
               });
    }
};

class MeshBuilder {
  public:
    // S1's grid(): nu x nv quads from the origin along du and dv, two triangles each, split alternately so no diagonal
    // runs one way across the grid. Triangles are wound so that their front face points along g.normal.
    void addGrid(const Grid& g)
    {
        noteIfFlat(g);
        const int stride = g.nu + 1;
        std::vector<core::Vec3> pts(static_cast<size_t>(stride * (g.nv + 1)));
        Lcg rng{g.seed};
        for (int j = 0; j <= g.nv; ++j) {
            for (int i = 0; i <= g.nu; ++i) {
                core::Vec3 p = g.origin + g.du * static_cast<float>(i) + g.dv * static_cast<float>(j);
                if (g.jitter > 0.0f && i > 0 && i < g.nu && j > 0 && j < g.nv) {
                    p += core::normalized(g.du) * ((rng.next01() - 0.5f) * 2.0f * g.jitter);
                    p += core::normalized(g.dv) * ((rng.next01() - 0.5f) * 2.0f * g.jitter);
                }
                if (g.noise == HeightNoise::DensePatch) {
                    p.y += densePatchNoise(p.x, p.z);
                }
                pts[static_cast<size_t>(j * stride + i)] = p;
            }
        }

        const auto base = static_cast<uint32_t>(verts_.size());
        for (const core::Vec3& p : pts) {
            verts_.push_back(JPH::Float3(p.x, p.y, p.z));
            top_ = std::max(top_, p.y);
        }
        const auto index = [&](int i, int j) { return static_cast<uint32_t>(j * stride + i); };
        for (int j = 0; j < g.nv; ++j) {
            for (int i = 0; i < g.nu; ++i) {
                if (inHole(g, i, j)) {
                    continue;
                }
                const uint32_t a = index(i, j), b = index(i + 1, j), c = index(i, j + 1), d = index(i + 1, j + 1);
                if (((i + j) & 1) == 0) {
                    addTriangle(pts, base, a, b, d, g.normal);
                    addTriangle(pts, base, a, d, c, g.normal);
                } else {
                    addTriangle(pts, base, a, b, c, g.normal);
                    addTriangle(pts, base, b, d, c, g.normal);
                }
            }
        }
    }

    [[nodiscard]] JPH::RefConst<JPH::Shape> build() const
    {
        JPH::MeshShapeSettings settings(verts_, tris_);
        const JPH::Shape::ShapeResult result = settings.Create();
        if (result.HasError()) {
            fatal("a mesh part did not build");
        }
        return result.Get();
    }

    // The flat grids of the built mesh `shape` (at the origin, unrotated) that are its top: nothing of the mesh rises
    // above them. Each takes the height Jolt stores its vertices at, which its quantisation against the mesh's bounds
    // may round, and is kept only if every triangle in its plane has that one height.
    [[nodiscard]] std::vector<FlatArea> flatAreas(const JPH::Shape& shape) const
    {
        constexpr float kInPlane = 0.005f; // m: a triangle whose corners are all this close lies in the plane
        std::vector<FlatArea> kept;
        for (FlatArea area : flats_) {
            if (area.y < top_) {
                continue;
            }
            JPH::Shape::GetTrianglesContext context;
            shape.GetTrianglesStart(context,
                                    JPH::AABox(JPH::Vec3(area.x0, area.y - kInPlane, area.z0),
                                               JPH::Vec3(area.x1, area.y + kInPlane, area.z1)),
                                    JPH::Vec3::sZero(), JPH::Quat::sIdentity(), JPH::Vec3::sOne());
            constexpr int kBatch = JPH::Shape::cGetTrianglesMinTrianglesRequested;
            std::array<JPH::Float3, 3 * kBatch> corners;
            std::vector<float> heights;
            for (;;) {
                const int n = shape.GetTrianglesNext(context, kBatch, corners.data());
                if (n == 0) {
                    break;
                }
                for (size_t c = 0; c < static_cast<size_t>(3 * n); c += 3) {
                    if (std::ranges::all_of(std::span{corners}.subspan(c, 3), [&area](const JPH::Float3& v) {
                            return std::fabs(v.y - area.y) <= kInPlane;
                        })) {
                        heights.insert(heights.end(), {corners[c].y, corners[c + 1].y, corners[c + 2].y});
                    }
                }
            }
            if (!heights.empty() && std::ranges::all_of(heights, [&heights](float h) { return h == heights[0]; })) {
                area.y = heights[0];
                kept.push_back(std::move(area));
            }
        }
        return kept;
    }

  private:
    // Whether the centre of cell (i, j) lies strictly inside one of the grid's holes, in the ground plane.
    static bool inHole(const Grid& g, int i, int j)
    {
        const core::Vec3 c = g.origin + g.du * (static_cast<float>(i) + 0.5f) + g.dv * (static_cast<float>(j) + 0.5f);
        return std::ranges::any_of(g.holes,
                                   [&](const Rect& r) { return c.x > r.x0 && c.x < r.x1 && c.z > r.z0 && c.z < r.z1; });
    }

    // Adds triangle (a, b, c), swapping b and c if that is what turns its front face towards `front`.
    void addTriangle(const std::vector<core::Vec3>& pts, uint32_t base, uint32_t a, uint32_t b, uint32_t c,
                     core::Vec3 front)
    {
        const core::Vec3 pa = pts[a], pb = pts[b], pc = pts[c];
        if (core::dot(core::cross(pb - pa, pc - pa), front) < 0.0f) {
            std::swap(b, c);
        }
        tris_.push_back(JPH::IndexedTriangle(base + a, base + b, base + c));
    }

    // A grid facing straight up, with no height noise and its axes along x and z, is a plane (its jitter moves the
    // vertices within it): a candidate for flatAreas.
    void noteIfFlat(const Grid& g)
    {
        const bool alongXz = (g.du.z == 0.0f && g.dv.x == 0.0f) || (g.du.x == 0.0f && g.dv.z == 0.0f);
        if (g.noise != HeightNoise::None || g.normal != core::Vec3{0.0f, 1.0f, 0.0f} || g.du.y != 0.0f ||
            g.dv.y != 0.0f || !alongXz) {
            return;
        }
        const core::Vec3 far = g.origin + g.du * static_cast<float>(g.nu) + g.dv * static_cast<float>(g.nv);
        const float cell = std::max(core::length(g.du), core::length(g.dv));
        FlatArea area{0,
                      std::min(g.origin.x, far.x),
                      std::min(g.origin.z, far.z),
                      std::max(g.origin.x, far.x),
                      std::max(g.origin.z, far.z),
                      g.origin.y,
                      {}};
        for (const Rect& h : g.holes) {
            area.holes.push_back(Rect{h.x0 - cell, h.z0 - cell, h.x1 + cell, h.z1 + cell});
        }
        flats_.push_back(std::move(area));
    }

    JPH::VertexList verts_;
    JPH::IndexedTriangleList tris_;
    std::vector<FlatArea> flats_;
    float top_ = -std::numeric_limits<float>::infinity(); // the highest vertex
};

JPH::RefConst<JPH::Shape> boxShape(core::Vec3 halfExtents)
{
    const JPH::BoxShapeSettings settings(toJolt(halfExtents));
    const JPH::Shape::ShapeResult result = settings.Create();
    if (result.HasError()) {
        fatal("a box part did not build");
    }
    return result.Get();
}

// S1's ramp: a convex wedge that rises along +X from the origin to a vertical lip, `length` long. Its height is
// length x sin / cos, from the deterministic sinCos, not a library tangent (ADR-002).
JPH::RefConst<JPH::Shape> wedgeShape(const WedgePart& w)
{
    float s = 0.0f;
    float c = 1.0f;
    core::det::sinCos(w.angleDeg * (core::kPi / 180.0f), s, c);
    const float h = w.length * s / c;
    const JPH::Array<JPH::Vec3> corners = {
        JPH::Vec3(0, 0, -w.halfWidth),       JPH::Vec3(0, 0, w.halfWidth),         JPH::Vec3(w.length, 0, -w.halfWidth),
        JPH::Vec3(w.length, 0, w.halfWidth), JPH::Vec3(w.length, h, -w.halfWidth), JPH::Vec3(w.length, h, w.halfWidth),
    };
    const JPH::ConvexHullShapeSettings settings(corners);
    const JPH::Shape::ShapeResult result = settings.Create();
    if (result.HasError()) {
        fatal("a wedge part did not build");
    }
    return result.Get();
}

} // namespace

// ---- the world -----------------------------------------------------------------------------------------------------

struct PhysicsWorld::Impl {
    Impl(const ArenaDef& arena, const HandlingDef& handling, WorldBuildOptions options)
        : spawns(arena.spawns), lootPoints(arena.lootPoints), features(arena.features),
          owner(std::this_thread::get_id())
    {
        assert(lootPoints.size() <= static_cast<std::size_t>(kMaxLootBoxes));
        system = std::make_unique<JPH::PhysicsSystem>();
        system->Init(kMaxBodies, 0, kMaxBodies, kMaxBodies, layers, objectVsBroadPhase, objectPairs);

        // The kart's chassis, a capsule along local Z (Jolt's capsules lie along Y, so a quarter turn about X), and
        // its wheel. sin and cos of 45 degrees are both this.
        constexpr float kRootHalf = 0.70710678118654752f;
        chassis =
            new JPH::RotatedTranslatedShape(JPH::Vec3::sZero(), JPH::Quat(kRootHalf, 0.0f, 0.0f, kRootHalf),
                                            new JPH::CapsuleShape(handling.chassisHalfLen, handling.chassisRadius));
        wheel = new JPH::SphereShape(handling.wheelRadius);
        wheelRadius = handling.wheelRadius;

        for (const ArenaPart& part : arena.parts) {
            std::visit([this](const auto& p) { addPart(p); }, part);
        }

        if (options.perturbBroadPhase) {
            perturbBroadPhase();
        } else if (options.optimizeBroadPhase) {
            system->OptimizeBroadPhase();
        }
    }

    // Whether this call is on the owner's thread. A call from another thread is counted, and the first one logged.
    // Thread ids can be reused once the owner has exited, so this finds a misuse in a running program; it is not a
    // lock.
    bool onOwnerThread() const
    {
        if (std::this_thread::get_id() == owner) {
            return true;
        }
        if (violations.fetch_add(1, std::memory_order_relaxed) == 0) {
            KR_LOG_ERROR("PhysicsWorld queried from a thread other than the one that built it; each thread needs a "
                         "world of its own");
        }
        return false;
    }

    // The cached sphere of that radius, adding it if there is room, or nullptr. The cache is the owner's: another
    // thread gets nullptr without reading it, so a misused world is not a data race on top of being a misuse.
    const JPH::Shape* cachedSphere(float radius, bool isOwner)
    {
        if (!isOwner) {
            return nullptr;
        }
        for (int i = 0; i < sphereCount; ++i) {
            if (spheres[static_cast<size_t>(i)].radius == radius) {
                return spheres[static_cast<size_t>(i)].shape.GetPtr();
            }
        }
        if (sphereCount == kSphereCacheSize) {
            return nullptr;
        }
        SphereSlot& slot = spheres[static_cast<size_t>(sphereCount++)];
        slot.radius = radius;
        slot.shape = new JPH::SphereShape(radius);
        return slot.shape.GetPtr();
    }

    // `regional`: the kart's queries (castShape, collideShape) use the regions of lever 2; the entities' castSphere,
    // spread over the arena, does not.
    void cast(const JPH::Shape* shape, core::Quat rot, core::Vec3 pos, core::Vec3 displacement, bool backFaces,
              HitList& out, bool isOwner, bool regional) const
    {
        clear(out);
        if (!isFinite(rot) || !isFinite(pos) || !isFinite(displacement)) {
            return; // nothing sensible to ask Jolt: no hits, the same on every peer
        }
        const JPH::Vec3 jDisplacement = toJolt(displacement);
        const JPH::RShapeCast shapeCast = JPH::RShapeCast::sFromWorldTransform(
            shape, JPH::Vec3::sOne(), JPH::RMat44::sRotationTranslation(toQuat(rot), JPH::RVec3(toJolt(pos))),
            jDisplacement);
        JPH::ShapeCastSettings settings;
        settings.SetBackFaceMode(backFaces ? JPH::EBackFaceMode::CollideWithBackFaces
                                           : JPH::EBackFaceMode::IgnoreBackFaces);
        settings.mUseShrunkenShapeAndConvexRadius = true;
        settings.mReturnDeepestPoint = true;
        settings.mActiveEdgeMode = JPH::EActiveEdgeMode::CollideOnlyWithActive;
        settings.mActiveEdgeMovementDirection = jDisplacement;
        SortedCastCollector collector(out, isOwner ? &rawHash : nullptr);
        if (regional) {
            // NarrowPhaseQuery::CastShape's broadphase box: the shape's start bounds, grown by the extra radius.
            JPH::AABox bounds = shapeCast.mShapeWorldBounds;
            bounds.ExpandBy(JPH::Vec3::sReplicate(settings.mExtraConvexRadius));
            JPH::AABox swept = bounds;
            swept.Translate(shapeCast.mDirection);
            swept.Encapsulate(bounds);
            if (const BodyRegion* region = regionHolding(swept, isOwner)) {
                castInRegion(*region, bounds, shapeCast, settings, collector);
                return;
            }
        }
        system->GetNarrowPhaseQuery().CastShape(shapeCast, settings, JPH::RVec3::sZero(), collector);
    }

    void collide(const JPH::Shape* shape, core::Quat rot, core::Vec3 pos, bool backFaces, bool removeInternalEdges,
                 HitList& out, bool isOwner) const
    {
        clear(out);
        if (!isFinite(rot) || !isFinite(pos)) {
            return;
        }
        JPH::CollideShapeSettings settings;
        settings.mMaxSeparationDistance = 0.0f;
        settings.mActiveEdgeMode = JPH::EActiveEdgeMode::CollideOnlyWithActive;
        settings.mBackFaceMode =
            backFaces ? JPH::EBackFaceMode::CollideWithBackFaces : JPH::EBackFaceMode::IgnoreBackFaces;
        const JPH::RMat44 centreOfMass = JPH::RMat44::sRotationTranslation(toQuat(rot), JPH::RVec3(toJolt(pos)))
                                             .PreTranslated(shape->GetCenterOfMass());
        DeepestOverlapCollector collector(out, isOwner ? &rawHash : nullptr);
        const JPH::NarrowPhaseQuery& query = system->GetNarrowPhaseQuery();
        if (removeInternalEdges) {
            // NarrowPhaseQuery::CollideShape's broadphase box: the shape's bounds, grown by the separation distance.
            JPH::AABox bounds = shape->GetWorldSpaceBounds(centreOfMass, JPH::Vec3::sOne());
            bounds.ExpandBy(JPH::Vec3::sReplicate(settings.mMaxSeparationDistance));
            if (const BodyRegion* region = regionHolding(bounds, isOwner)) {
                collideInRegion(*region, bounds, shape, centreOfMass, settings, collector);
            } else {
                query.CollideShapeWithInternalEdgeRemoval(shape, JPH::Vec3::sOne(), centreOfMass, settings,
                                                          JPH::RVec3::sZero(), collector);
            }
        } else {
            query.CollideShape(shape, JPH::Vec3::sOne(), centreOfMass, settings, JPH::RVec3::sZero(), collector);
        }
        collector.finish();
    }

    // Lever 2: a kept region whose box holds `box` grown by kRegionPad, or one gathered now that reaches kRegionReach
    // beyond it, replacing the least recently used. nullptr off the owner's thread (the regions are the owner's, as
    // the sphere cache is) and when more bodies are near than a region holds: then the query takes the long way.
    const BodyRegion* regionHolding(const JPH::AABox& box, bool isOwner) const
    {
        if (!isOwner) {
            return nullptr;
        }
        JPH::AABox wanted = box;
        wanted.ExpandBy(JPH::Vec3::sReplicate(kRegionPad));
        ++regionClock;
        // The last region served is checked first: a kart's queries come in a run.
        if (BodyRegion& last = regions[lastRegion]; last.lastUse != 0 && last.box.Contains(wanted)) {
            last.lastUse = regionClock;
            return &last;
        }
        size_t oldest = 0;
        for (size_t i = 0; i < regions.size(); ++i) {
            if (regions[i].lastUse != 0 && regions[i].box.Contains(wanted)) {
                regions[i].lastUse = regionClock;
                lastRegion = i;
                return &regions[i];
            }
            if (regions[i].lastUse < regions[oldest].lastUse) {
                oldest = i;
            }
        }
        BodyRegion& fresh = regions[oldest];
        fresh.box = wanted;
        fresh.box.ExpandBy(JPH::Vec3::sReplicate(kRegionReach));
        fresh.count = 0;
        RegionCollector collector(fresh);
        system->GetBroadPhaseQuery().CollideAABox(fresh.box, collector);
        fresh.lastUse = collector.full ? 0 : regionClock;
        lastRegion = oldest;
        if (collector.full) {
            ++regionOverflowCount;
            return nullptr;
        }
        return &fresh;
    }

    // NarrowPhaseQuery::CastShape over a region's bodies. A body is narrow-phased exactly when QuadTree::CastAABox
    // would have handed it on: the ray from the centre of the broadphase box `bounds`, along the move, meets the body's
    // box grown by the half extents of `bounds` nearer than the collector's early-out (the quadtree's own test, one
    // child at a time; a node's box holds its children's, so the leaf's test decides). Then it is narrow-phased as that
    // query does it, so every hit is the same. Only the order the bodies come in differs, which the sorted collector
    // hides and the raw arrival hash shows.
    void castInRegion(const BodyRegion& region, const JPH::AABox& bounds, const JPH::RShapeCast& cast,
                      const JPH::ShapeCastSettings& settings, JPH::CastShapeCollector& collector) const
    {
        const JPH::Vec3 origin = bounds.GetCenter();
        const JPH::Vec3 extent = bounds.GetExtent();
        const JPH::RayInvDirection invDirection(cast.mDirection);
        for (int i = 0; i < region.count; ++i) {
            const JPH::BodyLockRead lock(system->GetBodyLockInterfaceNoLock(), region.bodies[static_cast<size_t>(i)]);
            if (!lock.SucceededAndIsInBroadPhase()) {
                continue;
            }
            const JPH::Body& body = lock.GetBody();
            const JPH::AABox& b = body.GetWorldSpaceBounds();
            if (!(JPH::RayAABox(origin, invDirection, b.mMin - extent, b.mMax + extent) <
                  collector.GetPositiveEarlyOutFraction())) {
                continue;
            }
            const JPH::TransformedShape shape = body.GetTransformedShape();
            collector.OnBody(body);
            shape.CastShape(cast, settings, JPH::RVec3::sZero(), collector);
            collector.OnBodyEnd();
        }
    }

    // NarrowPhaseQuery::CollideShapeWithInternalEdgeRemoval over a region's bodies: the bodies whose boxes overlap the
    // broadphase box `bounds` (QuadTree::CollideAABox's test), each narrow-phased through the edge-removing wrapper
    // with that query's settings, one body at a time, as the wrapper flushes per body.
    void collideInRegion(const BodyRegion& region, const JPH::AABox& bounds, const JPH::Shape* shape,
                         const JPH::RMat44& centreOfMass, const JPH::CollideShapeSettings& base,
                         JPH::CollideShapeCollector& collector) const
    {
        JPH::CollideShapeSettings settings = base;
        settings.mActiveEdgeMode = JPH::EActiveEdgeMode::CollideWithAll;
        settings.mCollectFacesMode = JPH::ECollectFacesMode::CollectFaces;
        JPH::InternalEdgeRemovingCollector wrapper(collector, settings.mInternalEdgeRemovalVertexToleranceSq);
        for (int i = 0; i < region.count; ++i) {
            const JPH::BodyLockRead lock(system->GetBodyLockInterfaceNoLock(), region.bodies[static_cast<size_t>(i)]);
            if (!lock.SucceededAndIsInBroadPhase() || !lock.GetBody().GetWorldSpaceBounds().Overlaps(bounds)) {
                continue;
            }
            const JPH::Body& body = lock.GetBody();
            const JPH::TransformedShape bodyShape = body.GetTransformedShape();
            wrapper.OnBody(body);
            bodyShape.CollideShape(shape, JPH::Vec3::sOne(), centreOfMass, settings, JPH::RVec3::sZero(), wrapper);
            wrapper.OnBodyEnd();
        }
    }

    // The bodies whose boxes meet `box`, counted up to two, and the one there is when there is just one. It is a pure
    // function of `box` and the static world, whatever the thread and whatever the world was asked before: the
    // candidates come from the owner's region (lever 2) when one holds `box`, and from the broadphase itself otherwise
    // (another thread, or more bodies near than a region holds), asked for `box` grown by kRegionPad. Both candidate
    // sets hold every body whose box meets `box`, so the one predicate applied to each, GetWorldSpaceBounds().Overlaps
    // (box), finds the same bodies by construction; the pad keeps the broadphase's closed comparisons from deciding a
    // tie. Off the region, bodies are read through the locking interface, as every query from another thread is.
    struct BodiesMeeting {
        int count = 0;
        uint32_t only = 0; // the BodyID's index and sequence number, when count is 1
    };

    // bodiesMeeting's one predicate, applied to a candidate.
    static void noteIfMeeting(const JPH::Body& body, const JPH::AABox& box, BodiesMeeting& meeting)
    {
        if (body.GetWorldSpaceBounds().Overlaps(box)) {
            meeting.only = body.GetID().GetIndexAndSequenceNumber();
            ++meeting.count;
        }
    }

    BodiesMeeting bodiesMeeting(const JPH::AABox& box, bool isOwner) const
    {
        BodiesMeeting meeting;
        if (const BodyRegion* region = regionHolding(box, isOwner)) {
            for (int i = 0; i < region->count && meeting.count < 2; ++i) {
                const JPH::BodyLockRead lock(system->GetBodyLockInterfaceNoLock(),
                                             region->bodies[static_cast<size_t>(i)]);
                if (lock.SucceededAndIsInBroadPhase()) {
                    noteIfMeeting(lock.GetBody(), box, meeting);
                }
            }
            return meeting;
        }
        class Candidates final : public JPH::CollideShapeBodyCollector {
          public:
            Candidates(const JPH::BodyLockInterface& locks, const JPH::AABox& box, BodiesMeeting& meeting)
                : locks_(locks), box_(box), meeting_(meeting)
            {
            }
            void AddHit(const JPH::BodyID& id) override
            {
                const JPH::BodyLockRead lock(locks_, id);
                if (lock.SucceededAndIsInBroadPhase()) {
                    noteIfMeeting(lock.GetBody(), box_, meeting_);
                }
                if (meeting_.count >= 2) {
                    ForceEarlyOut();
                }
            }

          private:
            const JPH::BodyLockInterface& locks_;
            const JPH::AABox& box_;
            BodiesMeeting& meeting_;
        };
        JPH::AABox asked = box;
        asked.ExpandBy(JPH::Vec3::sReplicate(kRegionPad));
        Candidates candidates(system->GetBodyLockInterface(), box, meeting);
        system->GetBroadPhaseQuery().CollideAABox(asked, candidates);
        return meeting;
    }

    // Lever 3: castWheelProbe's answer over a flat area, or false when castShape must answer. The sphere's swept box,
    // with kRegionPad to spare, may meet one body only, and that body's flat area must hold the box's ground footprint
    // with kFlatInset to spare, so that no edge, side, hole or other body is within reach. The sphere must start more
    // than kFlatClearance above the plane: nearer, Jolt's rule for a cast that starts touching decides. Then the first
    // hit is where the sphere's lowest point reaches the plane. Every step is a function of the question and the static
    // world (bodiesMeeting), so the answer is the same on every thread and whatever was asked before.
    bool flatProbe(core::Vec3 from, core::Vec3 displacement, HitList& out, bool isOwner) const
    {
        constexpr float kFlatInset = 0.05f;      // m
        constexpr float kFlatClearance = 0.001f; // m: ten times Jolt's collision tolerance
        if (!(displacement.y < 0.0f) || !isFinite(from) || !isFinite(displacement)) {
            return false;
        }
        const float r = wheelRadius;
        const core::Vec3 to = from + displacement;
        JPH::AABox swept(JPH::Vec3(std::min(from.x, to.x) - r, to.y - r, std::min(from.z, to.z) - r),
                         JPH::Vec3(std::max(from.x, to.x) + r, from.y + r, std::max(from.z, to.z) + r));
        swept.ExpandBy(JPH::Vec3::sReplicate(kRegionPad));
        const BodiesMeeting meeting = bodiesMeeting(swept, isOwner);
        if (meeting.count != 1) {
            return false;
        }
        const uint32_t onlyBody = meeting.only;
        const Rect footprint{swept.mMin.GetX() - kFlatInset, swept.mMin.GetZ() - kFlatInset,
                             swept.mMax.GetX() + kFlatInset, swept.mMax.GetZ() + kFlatInset};
        const auto area = std::ranges::find_if(
            flatAreas, [&](const FlatArea& a) { return a.body == onlyBody && a.holds(footprint); });
        if (area == flatAreas.end() || !(from.y - r - area->y > kFlatClearance)) {
            return false;
        }
        clear(out);
        const float fraction = (from.y - r - area->y) / -displacement.y;
        if (fraction <= 1.0f) {
            QueryHit& hit = out.hits[0];
            hit.fraction = fraction;
            hit.body = onlyBody;
            hit.subShape = 0;
            hit.normal = {0.0f, 1.0f, 0.0f};
            hit.point = {from.x + displacement.x * fraction, area->y, from.z + displacement.z * fraction};
            hit.depth = 0.0f;
            out.count = 1;
        }
        return true;
    }

    // A cast's broadphase box is the shape's world bounds at the start, swept along the move, and an overlap's is its
    // world bounds where it stands: the box spanning the bounds at both ends contains both, for the move's whole
    // length.
    bool mayTouch(const JPH::Shape* shape, core::Quat rot, core::Vec3 from, core::Vec3 displacement) const
    {
        if (!isFinite(rot) || !isFinite(from) || !isFinite(displacement)) {
            return true;
        }
        const JPH::RMat44 start = JPH::RMat44::sRotationTranslation(toQuat(rot), JPH::RVec3(toJolt(from)))
                                      .PreTranslated(shape->GetCenterOfMass());
        JPH::AABox box = shape->GetWorldSpaceBounds(start, JPH::Vec3::sOne());
        JPH::AABox end = box;
        end.Translate(toJolt(displacement));
        box.Encapsulate(end);
        box.ExpandBy(JPH::Vec3::sReplicate(kMayTouchMargin));
        AnyBodyCollector collector;
        system->GetBroadPhaseQuery().CollideAABox(box, collector);
        return collector.found;
    }

    const JPH::Shape* queryShape(QueryShape s) const
    {
        return s == QueryShape::Chassis ? chassis.GetPtr() : wheel.GetPtr();
    }

    // The layers outlive the system that holds references to them: members are destroyed in reverse order.
    SingleBroadPhaseLayer layers;
    AllObjectsVsBroadPhase objectVsBroadPhase;
    AllObjectsVsObjects objectPairs;
    std::unique_ptr<JPH::PhysicsSystem> system;
    JPH::RefConst<JPH::Shape> chassis;
    JPH::RefConst<JPH::Shape> wheel;

    struct SphereSlot {
        float radius = 0.0f;
        JPH::RefConst<JPH::Shape> shape;
    };
    std::array<SphereSlot, kSphereCacheSize> spheres;
    int sphereCount = 0;

    int bodies = 0;
    std::array<SpawnPoint, kMaxKarts> spawns;
    std::vector<core::Vec3> lootPoints;
    ArenaFeatures features;
    std::thread::id owner;
    // The two diagnostics below are written from const queries, and the second only on the owner's thread.
    mutable std::atomic<uint64_t> violations{0};
    mutable uint64_t rawHash = core::kFnvOffset;
    // Lever 2's regions: a cache of broadphase answers for a static world, so no answer goes stale. Written from const
    // queries, on the owner's thread only, and never seen in a result.
    mutable std::array<BodyRegion, kRegions> regions{};
    mutable uint64_t regionClock = 0;
    mutable uint64_t regionOverflowCount = 0; // gathers that met more bodies than a region holds: a diagnostic
    mutable size_t lastRegion = 0;
    // Lever 3's flat areas, and the probe sphere's radius.
    std::vector<FlatArea> flatAreas;
    float wheelRadius = 0.0f;

  private:
    static JPH::Quat toQuat(core::Quat q) { return JPH::Quat(q.x, q.y, q.z, q.w); }

    JPH::BodyID addBody(const JPH::Shape* shape, core::Vec3 position)
    {
        const JPH::BodyCreationSettings settings(shape, JPH::RVec3(toJolt(position)), JPH::Quat::sIdentity(),
                                                 JPH::EMotionType::Static, kLayerStatic);
        const JPH::BodyID id = system->GetBodyInterface().CreateAndAddBody(settings, JPH::EActivation::DontActivate);
        if (id.IsInvalid()) {
            fatal("a body could not be added");
        }
        ++bodies;
        return id;
    }

    void addPart(const BoxPart& box) { addBody(boxShape(box.halfExtents).GetPtr(), box.center); }

    void addPart(const WedgePart& wedge) { addBody(wedgeShape(wedge).GetPtr(), wedge.origin); }

    void addPart(const MeshPart& mesh)
    {
        MeshBuilder builder;
        for (const Grid& g : mesh.grids) {
            builder.addGrid(g);
        }
        const JPH::RefConst<JPH::Shape> shape = builder.build();
        const uint32_t body = addBody(shape.GetPtr(), {}).GetIndexAndSequenceNumber();
        for (FlatArea& area : builder.flatAreas(*shape)) {
            area.body = body;
            flatAreas.push_back(std::move(area));
        }
    }

    // Same arena bodies, same BodyIDs, a different broadphase tree: decoys go in and come out again, and the tree is
    // not optimised, so a test can show that no result depends on the tree.
    void perturbBroadPhase()
    {
        JPH::BodyInterface& bodyInterface = system->GetBodyInterface();
        const JPH::RefConst<JPH::Shape> decoy = boxShape({3.0f, 3.0f, 3.0f});
        std::array<JPH::BodyID, 64> ids;
        for (size_t i = 0; i < ids.size(); ++i) {
            const JPH::BodyCreationSettings settings(decoy,
                                                     JPH::RVec3(static_cast<float>(i % 8) * 37.0f - 150.0f, 5.0f,
                                                                static_cast<float>(i / 8) * 41.0f - 250.0f),
                                                     JPH::Quat::sIdentity(), JPH::EMotionType::Static, kLayerStatic);
            ids[i] = bodyInterface.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
        }
        for (int i = 63; i >= 0; i -= 2) {
            bodyInterface.RemoveBody(ids[static_cast<size_t>(i)]);
            bodyInterface.DestroyBody(ids[static_cast<size_t>(i)]);
        }
        for (int i = 62; i >= 0; i -= 2) {
            bodyInterface.RemoveBody(ids[static_cast<size_t>(i)]);
            bodyInterface.DestroyBody(ids[static_cast<size_t>(i)]);
        }
    }
};

PhysicsWorld::PhysicsWorld(const ArenaDef& arena, const HandlingDef& handling, WorldBuildOptions options)
{
    // The build rounds floats (ramp heights, jittered vertices, noise) and Jolt builds trees from them, so it runs in
    // the simulation's own floating-point state, whatever the caller's thread was left in.
    const core::ScopedSimFpState simState;
    ensureJoltRuntime();
    impl_ = std::make_unique<Impl>(arena, handling, options);
}

PhysicsWorld::~PhysicsWorld() = default;

void PhysicsWorld::castShape(QueryShape s, core::Quat rot, core::Vec3 pos, core::Vec3 displacement, bool backFaces,
                             HitList& out) const
{
    assert(core::simFpStateActive());
    impl_->cast(impl_->queryShape(s), rot, pos, displacement, backFaces, out, impl_->onOwnerThread(), true);
}

void PhysicsWorld::castSphere(float radius, core::Vec3 pos, core::Vec3 displacement, HitList& out) const
{
    assert(core::simFpStateActive());
    const bool isOwner = impl_->onOwnerThread();
    if (!(radius > 0.0f) || !std::isfinite(radius)) {
        clear(out);
        return;
    }
    JPH::RefConst<JPH::Shape> uncached; // keeps a sphere made for this one query alive until it is done
    const JPH::Shape* shape = impl_->cachedSphere(radius, isOwner);
    if (shape == nullptr) {
        uncached = new JPH::SphereShape(radius);
        shape = uncached.GetPtr();
    }
    impl_->cast(shape, core::Quat{}, pos, displacement, false, out, isOwner, false);
}

void PhysicsWorld::castWheelProbe(core::Vec3 from, core::Vec3 displacement, HitList& out) const
{
    assert(core::simFpStateActive());
    const bool isOwner = impl_->onOwnerThread();
    if (!impl_->flatProbe(from, displacement, out, isOwner)) {
        impl_->cast(impl_->wheel.GetPtr(), core::Quat{}, from, displacement, false, out, isOwner, true);
    }
}

void PhysicsWorld::collideShape(QueryShape s, core::Quat rot, core::Vec3 pos, bool backFaces, HitList& out) const
{
    assert(core::simFpStateActive());
    impl_->collide(impl_->queryShape(s), rot, pos, backFaces, true, out, impl_->onOwnerThread());
}

bool PhysicsWorld::mayTouchBodies(QueryShape s, core::Quat rot, core::Vec3 from, core::Vec3 displacement) const
{
    assert(core::simFpStateActive());
    static_cast<void>(impl_->onOwnerThread()); // counted like any query; the broadphase itself is safe to read
    return impl_->mayTouch(impl_->queryShape(s), rot, from, displacement);
}

float PhysicsWorld::chassisPenetration(core::Quat rot, core::Vec3 pos) const
{
    assert(core::simFpStateActive());
    HitList hits;
    impl_->collide(impl_->chassis.GetPtr(), rot, pos, false, false, hits, impl_->onOwnerThread());
    float deepest = 0.0f;
    for (int i = 0; i < hits.count; ++i) {
        deepest = std::max(deepest, hits.hits[static_cast<size_t>(i)].depth);
    }
    return deepest;
}

int PhysicsWorld::bodyCount() const
{
    return impl_->bodies;
}

const std::array<SpawnPoint, kMaxKarts>& PhysicsWorld::spawns() const
{
    return impl_->spawns;
}

std::span<const core::Vec3> PhysicsWorld::lootPoints() const
{
    return impl_->lootPoints;
}

const ArenaFeatures& PhysicsWorld::features() const
{
    return impl_->features;
}

uint64_t PhysicsWorld::rawArrivalOrderHash() const
{
    return impl_->rawHash;
}

uint64_t PhysicsWorld::regionOverflows() const
{
    return impl_->regionOverflowCount;
}

uint64_t PhysicsWorld::ownerThreadViolations() const
{
    return impl_->violations.load(std::memory_order_relaxed);
}

void keepDeepestSorted(std::span<const QueryHit> all, HitList& out)
{
    clear(out);
    for (const QueryHit& hit : all) {
        insertCapped(out, hit, deeperFirst);
    }
    std::sort(out.hits.begin(), out.hits.begin() + out.count, bodyThenSubShapeLess);
}

} // namespace kr::sim
