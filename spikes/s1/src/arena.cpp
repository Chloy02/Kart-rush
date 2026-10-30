// Spike S1 - arena construction and sorted queries.
#include "arena.h"

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/IssueReporting.h>
#include <Jolt/Core/Memory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Geometry/IndexedTriangle.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollector.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include <cstdarg>

namespace s1 {

using namespace JPH;

namespace {

void traceImpl(const char* fmt, ...)
{
    va_list list;
    va_start(list, fmt);
    std::vfprintf(stderr, fmt, list);
    va_end(list);
    std::fputc('\n', stderr);
}

constexpr ObjectLayer kLayerStatic = 0;

class BpLayers final : public BroadPhaseLayerInterface {
public:
    uint GetNumBroadPhaseLayers() const override { return 1; }
    BroadPhaseLayer GetBroadPhaseLayer(ObjectLayer) const override { return BroadPhaseLayer(0); }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(BroadPhaseLayer) const override { return "static"; }
#endif
};
class ObjVsBp final : public ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(ObjectLayer, BroadPhaseLayer) const override { return true; }
};
class ObjPair final : public ObjectLayerPairFilter {
public:
    bool ShouldCollide(ObjectLayer, ObjectLayer) const override { return true; }
};

// Deterministic LCG for arena jitter (arena build only; not sim state).
struct Lcg {
    uint32_t s;
    float next01() { s = s * 1664525u + 1013904223u; return (float)(s >> 8) * (1.0f / 16777216.0f); }
};

struct MeshBuilder {
    VertexList verts;
    IndexedTriangleList tris;
    uint32_t vert(float x, float y, float z) { verts.push_back(Float3(x, y, z)); return (uint32_t)verts.size() - 1; }
    // Adds a triangle whose front face points along wantNormal.
    void tri(uint32_t a, uint32_t b, uint32_t c, Vec3 wantNormal)
    {
        Vec3 va(verts[a]), vb(verts[b]), vc(verts[c]);
        Vec3 n = (vb - va).Cross(vc - va);
        if (n.Dot(wantNormal) < 0.0f) std::swap(b, c);
        tris.push_back(IndexedTriangle(a, b, c));
    }
    // Grid of quads on the plane spanned by u (nu cells) and v (nv cells) from origin.
    float (*heightFn)(float x, float z) = nullptr; // optional vertical displacement (world x, z)
    void grid(Vec3 origin, Vec3 du, Vec3 dv, int nu, int nv, Vec3 normal, float jitter, uint32_t seed,
              const bool* skipCell = nullptr)
    {
        Lcg rng{seed};
        uint32_t base = (uint32_t)verts.size();
        for (int j = 0; j <= nv; ++j)
            for (int i = 0; i <= nu; ++i) {
                Vec3 p = origin + du * (float)i + dv * (float)j;
                if (jitter > 0.0f && i > 0 && i < nu && j > 0 && j < nv) {
                    p += du.Normalized() * ((rng.next01() - 0.5f) * 2.0f * jitter);
                    p += dv.Normalized() * ((rng.next01() - 0.5f) * 2.0f * jitter);
                }
                if (heightFn != nullptr) p.SetY(p.GetY() + heightFn(p.GetX(), p.GetZ()));
                vert(p.GetX(), p.GetY(), p.GetZ());
            }
        auto idx = [&](int i, int j) { return base + (uint32_t)(j * (nu + 1) + i); };
        for (int j = 0; j < nv; ++j)
            for (int i = 0; i < nu; ++i) {
                if (skipCell != nullptr && skipCell[j * nu + i]) continue;
                uint32_t a = idx(i, j), b = idx(i + 1, j), c = idx(i, j + 1), d = idx(i + 1, j + 1);
                if (((i + j) & 1) == 0) { tri(a, b, d, normal); tri(a, d, c, normal); }
                else { tri(a, b, c, normal); tri(b, d, c, normal); }
            }
    }
    RefConst<Shape> build()
    {
        MeshShapeSettings s(verts, tris);
        Shape::ShapeResult r = s.Create();
        S1_CHECK(!r.HasError(), "mesh build failed");
        return r.Get();
    }
};

RefConst<Shape> makeBox(Vec3 halfExtent)
{
    BoxShapeSettings s(halfExtent);
    Shape::ShapeResult r = s.Create();
    S1_CHECK(!r.HasError(), "box build failed");
    return r.Get();
}

QueryStats gStats;

void insertSorted(HitList& out, const Hit& h)
{
    gStats.hits++;
    uint32_t key[2] = {h.body, h.subShape};
    gStats.rawOrderHash = fnv1a(key, sizeof(key), gStats.rawOrderHash);
    if (out.count > 0 && hitLess(h, out.hits[out.count - 1])) gStats.outOfOrder++;
    if (out.count == kMaxHits) {
        if (!hitLess(h, out.hits[kMaxHits - 1])) { ++out.overflow; return; }
        --out.count;
        ++out.overflow;
    }
    int i = out.count;
    while (i > 0 && hitLess(h, out.hits[i - 1])) { out.hits[i] = out.hits[i - 1]; --i; }
    out.hits[i] = h;
    ++out.count;
}

Vec3 normalFromAxis(Vec3 axis)
{
    float len = axis.Length();
    return len > 1.0e-12f ? -axis / len : Vec3(0.0f, 1.0f, 0.0f);
}

class SortedCastCollector final : public CastShapeCollector {
public:
    explicit SortedCastCollector(HitList& out) : mOut(out) {}
    void AddHit(const ShapeCastResult& r) override
    {
        Hit h{r.mFraction, r.mBodyID2.GetIndexAndSequenceNumber(), r.mSubShapeID2.GetValue(),
              normalFromAxis(r.mPenetrationAxis), Vec3(r.mContactPointOn2), r.mPenetrationDepth};
        insertSorted(mOut, h);
    }

private:
    HitList& mOut;
};

class SortedCollideCollector final : public CollideShapeCollector {
public:
    explicit SortedCollideCollector(HitList& out) : mOut(out) {}
    void AddHit(const CollideShapeResult& r) override
    {
        // Sort key for overlaps: deepest first, then (body, subshape). A capped list keeps the deepest.
        Hit h{-r.mPenetrationDepth, r.mBodyID2.GetIndexAndSequenceNumber(), r.mSubShapeID2.GetValue(),
              normalFromAxis(r.mPenetrationAxis), Vec3(r.mContactPointOn2), r.mPenetrationDepth};
        insertSorted(mOut, h);
    }

private:
    HitList& mOut;
};

} // namespace

QueryStats& queryStats() { return gStats; }

void joltInitOnce()
{
    static bool done = false;
    if (done) return;
    done = true;
    RegisterDefaultAllocator();
    Trace = traceImpl;
    Factory::sInstance = new Factory();
    RegisterTypes();
}

Arena::Arena(const HandlingDef& def, ArenaOptions opt) : mDef(def), mOpt(opt)
{
    joltInitOnce();
    mBpLayers = std::make_unique<BpLayers>();
    mObjVsBp = std::make_unique<ObjVsBp>();
    mObjPair = std::make_unique<ObjPair>();
    mSystem = std::make_unique<PhysicsSystem>();
    mSystem->Init(1024, 0, 1024, 1024, *mBpLayers, *mObjVsBp, *mObjPair);
    mTemp = std::make_unique<TempAllocatorImpl>(8 * 1024 * 1024);

    // Kart chassis: capsule along local Z (Jolt capsules are along Y).
    mChassis = new RotatedTranslatedShape(Vec3::sZero(), Quat::sRotation(Vec3::sAxisX(), 0.5f * JPH_PI),
                                          new CapsuleShape(def.chassisHalfLen, def.chassisRadius));
    mWheel = new SphereShape(def.wheelRadius);
    build();
}

Arena::~Arena() = default;

const Shape* Arena::sphereShape(float radius)
{
    for (int i = 0; i < 4; ++i) {
        if (mSpheres[i] != nullptr && mSphereRadii[i] == radius) return mSpheres[i].GetPtr();
        if (mSpheres[i] == nullptr) {
            mSpheres[i] = new SphereShape(radius);
            mSphereRadii[i] = radius;
            return mSpheres[i].GetPtr();
        }
    }
    S1_CHECK(false, "too many sphere radii");
    return nullptr;
}

BodyID Arena::addStatic(const Shape* shape, Vec3 pos, Quat rot)
{
    BodyCreationSettings s(shape, RVec3(pos), rot, EMotionType::Static, kLayerStatic);
    BodyID id = mSystem->GetBodyInterface().CreateAndAddBody(s, EActivation::DontActivate);
    S1_CHECK(!id.IsInvalid(), "body creation failed");
    ++mNumBodies;
    return id;
}

void Arena::build()
{
    using namespace layout;
    const Vec3 up(0, 1, 0);

    // 1. Floor: one coarse MeshShape (4 m cells) with holes where the seam strips go.
    {
        const float x0 = -200.0f, z0 = -280.0f, cell = 4.0f;
        const int nx = 100, nz = 110;
        static bool skip[nx * nz];
        for (int j = 0; j < nz; ++j)
            for (int i = 0; i < nx; ++i) {
                float cx = x0 + (i + 0.5f) * cell, cz = z0 + (j + 0.5f) * cell;
                bool inX = cx > kStripX0 && cx < kStripX1;
                bool inStrip = (cz > kSeamZ0 && cz < kSeamZ1) || (cz > kSliverZ0 && cz < kSliverZ1) ||
                               (cz > kTileZ0 && cz < kTileZ1);
                bool inDense = cx > kDenseX0 && cx < kDenseX0 + kDenseSize && cz > kDenseZ0 && cz < kDenseZ0 + kDenseSize;
                skip[j * nx + i] = (inX && inStrip) || inDense;
            }
        MeshBuilder m;
        m.grid(Vec3(x0, 0, z0), Vec3(cell, 0, 0), Vec3(0, 0, cell), nx, nz, up, 0.0f, 1, skip);
        addStatic(m.build(), Vec3::sZero());
    }
    // 2. Seam strip: 0.25 m triangles, one MeshShape (internal edges everywhere).
    {
        MeshBuilder m;
        m.grid(Vec3(kStripX0, 0, kSeamZ0), Vec3(0.25f, 0, 0), Vec3(0, 0, 0.25f), 320, 32, up, 0.0f, 2);
        addStatic(m.build(), Vec3::sZero());
    }
    // 3. Sliver strip: 0.5 m grid with in-plane jittered vertices (thin slivers, still flat).
    {
        MeshBuilder m;
        m.grid(Vec3(kStripX0, 0, kSliverZ0), Vec3(0.5f, 0, 0), Vec3(0, 0, 0.5f), 160, 16, up, 0.2f, 3);
        addStatic(m.build(), Vec3::sZero());
    }
    // 4. Tile strip: 80 separate 1 m boxes (cross-body seams with rounded convex-radius edges).
    {
        RefConst<Shape> tile = makeBox(Vec3(0.5f, 0.25f, 0.5f * (kTileZ1 - kTileZ0)));
        for (int i = 0; i < 80; ++i)
            addStatic(tile, Vec3(kStripX0 + 0.5f + (float)i, -0.25f, 0.5f * (kTileZ0 + kTileZ1)));
    }
    // 5. Ramps 15/25/35 deg: convex wedges with a vertical back face (the lip).
    for (int r = 0; r < 3; ++r) {
        float h = kRampLen * JPH::Tan(JPH::DegreesToRadians(kRampDeg[r]));
        Array<Vec3> pts = {Vec3(0, 0, -kRampHalfW), Vec3(0, 0, kRampHalfW), Vec3(kRampLen, 0, -kRampHalfW),
                           Vec3(kRampLen, 0, kRampHalfW), Vec3(kRampLen, h, -kRampHalfW), Vec3(kRampLen, h, kRampHalfW)};
        ConvexHullShapeSettings s(pts);
        Shape::ShapeResult res = s.Create();
        S1_CHECK(!res.HasError(), "ramp build failed");
        addStatic(res.Get(), Vec3(kRampX0, 0, kRampZ[r]));
    }
    // 6. Bridge deck 3 m up: a closed triangle-mesh slab (1 m cells on top), over the ground road.
    {
        MeshBuilder m;
        float y1 = kBridgeTop, y0 = kBridgeTop - kBridgeThick;
        int nx = (int)(kBridgeX1 - kBridgeX0), nz = (int)(kBridgeZ1 - kBridgeZ0);
        m.grid(Vec3(kBridgeX0, y1, kBridgeZ0), Vec3(1, 0, 0), Vec3(0, 0, 1), nx, nz, up, 0.0f, 4);
        m.grid(Vec3(kBridgeX0, y0, kBridgeZ0), Vec3(1, 0, 0), Vec3(0, 0, 1), nx, nz, -up, 0.0f, 5);
        m.grid(Vec3(kBridgeX0, y0, kBridgeZ0), Vec3(1, 0, 0), Vec3(0, kBridgeThick, 0), nx, 1, Vec3(0, 0, -1), 0.0f, 6);
        m.grid(Vec3(kBridgeX0, y0, kBridgeZ1), Vec3(1, 0, 0), Vec3(0, kBridgeThick, 0), nx, 1, Vec3(0, 0, 1), 0.0f, 7);
        m.grid(Vec3(kBridgeX0, y0, kBridgeZ0), Vec3(0, 0, 1), Vec3(0, kBridgeThick, 0), nz, 1, Vec3(-1, 0, 0), 0.0f, 8);
        m.grid(Vec3(kBridgeX1, y0, kBridgeZ0), Vec3(0, 0, 1), Vec3(0, kBridgeThick, 0), nz, 1, Vec3(1, 0, 0), 0.0f, 9);
        addStatic(m.build(), Vec3::sZero());
        // 0.2 m-thick railings on both deck edges.
        RefConst<Shape> rail = makeBox(Vec3(0.5f * (kBridgeX1 - kBridgeX0), 0.5f * kRailHeight, 0.5f * kRailThick));
        float cx = 0.5f * (kBridgeX0 + kBridgeX1), cy = kBridgeTop + 0.5f * kRailHeight;
        addStatic(rail, Vec3(cx, cy, kBridgeZ0 + 0.5f * kRailThick));
        addStatic(rail, Vec3(cx, cy, kBridgeZ1 - 0.5f * kRailThick));
    }
    // 7. 1 m ledge platform.
    addStatic(makeBox(Vec3(0.5f * (kLedgeX1 - kLedgeX0), 0.5f * kLedgeTop, 0.5f * (kLedgeZ1 - kLedgeZ0))),
              Vec3(0.5f * (kLedgeX0 + kLedgeX1), 0.5f * kLedgeTop, 0.5f * (kLedgeZ0 + kLedgeZ1)));
    // 8. Long wall: one box, face at kWallFaceZ facing +z.
    mWallBody = addStatic(makeBox(Vec3(0.5f * (kWallX1 - kWallX0), 0.5f * kWallHeight, 0.5f)),
                          Vec3(0.5f * (kWallX0 + kWallX1), 0.5f * kWallHeight, kWallFaceZ - 0.5f));
    // 9. Segmented wall: 80 abutting 2 m boxes (rounded vertical seams every 2 m).
    {
        RefConst<Shape> seg = makeBox(Vec3(1.0f, 0.5f * kWallHeight, 0.5f));
        for (int i = 0; i < 80; ++i)
            addStatic(seg, Vec3(kWallX0 + 1.0f + 2.0f * (float)i, 0.5f * kWallHeight, kSegWallFaceZ - 0.5f));
    }
    // 10. Mesh wall: one-sided 0.25 m triangles facing +z (no volume behind it).
    {
        MeshBuilder m;
        m.grid(Vec3(kWallX0, 0, kMeshWallFaceZ), Vec3(0.25f, 0, 0), Vec3(0, 0.25f, 0), 640, 12, Vec3(0, 0, 1), 0.0f, 10);
        addStatic(m.build(), Vec3::sZero());
    }

    // 11. Dense bumpy patch (rough detail mesh): 0.025 m cells, +-1.5 cm noise, split over 4 mesh bodies so
    //     a chassis landing on the shared corner collects >256 triangle contacts from several bodies.
    {
        auto noise = [](float x, float z) -> float {
            float lx = x - kDenseX0, lz = z - kDenseZ0;
            if (lx <= 1e-3f || lz <= 1e-3f || lx >= kDenseSize - 1e-3f || lz >= kDenseSize - 1e-3f) return 0.0f;
            uint32_t h = (uint32_t)(int32_t)(lx / kDenseCell + 0.5f) * 73856093u ^ (uint32_t)(int32_t)(lz / kDenseCell + 0.5f) * 19349663u;
            h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
            return ((float)(h & 0xFFFFu) / 65535.0f - 0.5f) * 0.03f;
        };
        for (int b = 0; b < 4; ++b) {
            MeshBuilder m;
            m.heightFn = noise;
            float half = 0.5f * kDenseSize;
            int n = (int)(half / kDenseCell + 0.5f);
            m.grid(Vec3(kDenseX0 + half * (float)(b % 2), 0, kDenseZ0 + half * (float)(b / 2)), Vec3(kDenseCell, 0, 0),
                   Vec3(0, 0, kDenseCell), n, n, up, 0.0f, 11);
            addStatic(m.build(), Vec3::sZero());
        }
    }

    // 12. Inside corner: a perpendicular end wall closing the long wall at x = kCornerX (created last).
    addStatic(makeBox(Vec3(0.5f, 0.5f * kWallHeight, 10.0f)), Vec3(kCornerX + 0.5f, 0.5f * kWallHeight, kWallFaceZ + 10.0f));

    if (mOpt.perturbBroadPhase) {
        // Same arena bodies (same IDs), but a different broadphase tree: insert and remove decoys.
        BodyInterface& bi = mSystem->GetBodyInterface();
        RefConst<Shape> decoy = makeBox(Vec3(3, 3, 3));
        BodyID ids[64];
        for (int i = 0; i < 64; ++i) {
            BodyCreationSettings s(decoy, RVec3((float)(i % 8) * 37.0f - 150.0f, 5.0f, (float)(i / 8) * 41.0f - 250.0f),
                                   Quat::sIdentity(), EMotionType::Static, kLayerStatic);
            ids[i] = bi.CreateAndAddBody(s, EActivation::DontActivate);
        }
        for (int i = 63; i >= 0; i -= 2) { bi.RemoveBody(ids[i]); bi.DestroyBody(ids[i]); }
        for (int i = 62; i >= 0; i -= 2) { bi.RemoveBody(ids[i]); bi.DestroyBody(ids[i]); }
    }
    if (mOpt.optimizeBroadPhase && !mOpt.perturbBroadPhase) mSystem->OptimizeBroadPhase();
}

void Arena::castShape(const Shape* shape, Quat rot, Vec3 pos, Vec3 displacement, HitList& out, bool backFaces)
{
    out.count = 0;
    out.overflow = 0;
    RShapeCast cast = RShapeCast::sFromWorldTransform(shape, Vec3::sOne(), RMat44::sRotationTranslation(rot, RVec3(pos)),
                                                      displacement);
    ShapeCastSettings ss;
    ss.SetBackFaceMode(backFaces ? EBackFaceMode::CollideWithBackFaces : EBackFaceMode::IgnoreBackFaces);
    ss.mUseShrunkenShapeAndConvexRadius = true;
    ss.mReturnDeepestPoint = true;
    ss.mActiveEdgeMode = EActiveEdgeMode::CollideOnlyWithActive;
    ss.mActiveEdgeMovementDirection = displacement;
    SortedCastCollector collector(out);
    mSystem->GetNarrowPhaseQuery().CastShape(cast, ss, RVec3::sZero(), collector);
}

void Arena::collideShape(const Shape* shape, Quat rot, Vec3 pos, float maxSeparation, HitList& out,
                         bool internalEdgeRemoval, bool backFaces)
{
    out.count = 0;
    out.overflow = 0;
    CollideShapeSettings cs;
    cs.mMaxSeparationDistance = maxSeparation;
    cs.mActiveEdgeMode = EActiveEdgeMode::CollideOnlyWithActive;
    cs.mBackFaceMode = backFaces ? EBackFaceMode::CollideWithBackFaces : EBackFaceMode::IgnoreBackFaces;
    RMat44 com = RMat44::sRotationTranslation(rot, RVec3(pos)).PreTranslated(shape->GetCenterOfMass());
    SortedCollideCollector collector(out);
    if (internalEdgeRemoval)
        mSystem->GetNarrowPhaseQuery().CollideShapeWithInternalEdgeRemoval(shape, Vec3::sOne(), com, cs, RVec3::sZero(),
                                                                           collector);
    else
        mSystem->GetNarrowPhaseQuery().CollideShape(shape, Vec3::sOne(), com, cs, RVec3::sZero(), collector);
}

float Arena::chassisPenetration(Quat rot, Vec3 pos)
{
    HitList hl;
    collideShape(mChassis.GetPtr(), rot, pos, 0.0f, hl, false);
    float deepest = 0.0f;
    for (int i = 0; i < hl.count; ++i) deepest = hl.hits[i].depth > deepest ? hl.hits[i].depth : deepest;
    return deepest;
}

} // namespace s1
