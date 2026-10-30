// Jolt check: a static MeshShape terrain plus boxes, a fixed set of ray casts and
// sphere casts, hits sorted by (fraction, BodyID, SubShapeID) and hashed with FNV-1a.
#include "s0.hpp"

#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/StreamWrapper.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdio>
#include <sstream>
#include <string>
#include <tuple>

namespace s0 {

namespace {

void traceImpl(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    std::vfprintf(stderr, fmt, args);
    va_end(args);
    std::fputc('\n', stderr);
}

namespace Layers {
constexpr JPH::ObjectLayer NON_MOVING = 0;
constexpr JPH::ObjectLayer MOVING = 1;
}  // namespace Layers

class BroadPhaseLayers final : public JPH::BroadPhaseLayerInterface {
public:
    JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override {
        return JPH::BroadPhaseLayer(JPH::BroadPhaseLayer::Type(layer == Layers::NON_MOVING ? 0 : 1));
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override {
        return layer.GetValue() == 0 ? "NON_MOVING" : "MOVING";
    }
#endif
};

class ObjectVsBroadPhase final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer, JPH::BroadPhaseLayer) const override { return true; }
};

class ObjectPairs final : public JPH::ObjectLayerPairFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer, JPH::ObjectLayer) const override { return true; }
};

// One hit as hashed. Ordering: (fraction, body, subShape), then every other field
// by its bit pattern, so the sort is a total order over everything that is hashed.
struct Hit {
    float fraction;
    uint32_t body;
    uint32_t subShape;
    std::array<uint32_t, 8> rest;  // normal xyz, contact xyz, depth, back-face flag (raw bits)

    bool operator<(const Hit& o) const {
        if (fraction != o.fraction) return fraction < o.fraction;
        const uint32_t fa = std::bit_cast<uint32_t>(fraction), fb = std::bit_cast<uint32_t>(o.fraction);
        return std::tie(body, subShape, fa, rest) < std::tie(o.body, o.subShape, fb, o.rest);
    }
    void hashInto(Fnv1a64& f) const {
        f.f32(fraction);
        f.u32(body);
        f.u32(subShape);
        for (uint32_t r : rest) f.u32(r);
    }
};

uint32_t bits(float v) { return std::bit_cast<uint32_t>(v); }

struct QueryStats {
    int hits = 0;
    int boxHits = 0;
    int nan = 0;
};

}  // namespace

int runJoltCheck(const TriMesh& mesh, const std::vector<BoxDesc>& boxes, const char* dumpPath) {
    JPH::RegisterDefaultAllocator();
    JPH::Trace = traceImpl;
    JPH::Factory::sInstance = new JPH::Factory();
    JPH::RegisterTypes();
    int failures = 0;
    const bool versionOk = JPH::VerifyJoltVersionID();
    if (!versionOk) {
        std::printf("jolt: FAIL VerifyJoltVersionID() mismatch between library and this TU\n");
        ++failures;
    }

    BroadPhaseLayers bpLayers;
    ObjectVsBroadPhase objVsBp;
    ObjectPairs objPairs;
    auto* physics = new JPH::PhysicsSystem();
    physics->Init(64, 0, 64, 64, bpLayers, objVsBp, objPairs);
    JPH::BodyInterface& bodies = physics->GetBodyInterfaceNoLock();

    // --- the arena, created in a fixed order -------------------------------------------------
    JPH::VertexList vlist;
    for (int v = 0; v < mesh.vertexCount(); ++v)
        vlist.push_back(JPH::Float3(mesh.verts[3 * v], mesh.verts[3 * v + 1], mesh.verts[3 * v + 2]));
    JPH::IndexedTriangleList tlist;
    for (int t = 0; t < mesh.triangleCount(); ++t)
        tlist.push_back(JPH::IndexedTriangle(JPH::uint32(mesh.tris[3 * t]), JPH::uint32(mesh.tris[3 * t + 1]),
                                             JPH::uint32(mesh.tris[3 * t + 2]), 0));
    JPH::MeshShapeSettings meshSettings(std::move(vlist), std::move(tlist));
    JPH::ShapeSettings::ShapeResult meshResult = meshSettings.Create();
    if (meshResult.HasError()) {
        std::printf("jolt: FAIL MeshShape: %s\n", meshResult.GetError().c_str());
        return 1;
    }
    JPH::RefConst<JPH::Shape> meshShape = meshResult.Get();

    // Hash the built BVH (SaveBinaryState) to see whether shape building itself agrees.
    std::ostringstream meshBytes(std::ios::binary);
    {
        JPH::StreamOutWrapper out(meshBytes);
        meshShape->SaveBinaryState(out);
    }
    const std::string meshState = meshBytes.str();
    Fnv1a64 meshHash;
    meshHash.bytes(meshState.data(), meshState.size());

    const JPH::BodyID terrainId = bodies.CreateAndAddBody(
        JPH::BodyCreationSettings(meshShape, JPH::RVec3::sZero(), JPH::Quat::sIdentity(), JPH::EMotionType::Static,
                                  Layers::NON_MOVING),
        JPH::EActivation::DontActivate);
    for (const BoxDesc& b : boxes) {
        const JPH::Quat rot = JPH::Quat::sRotation(JPH::Vec3::sAxisY(), b.yaw) *
                              JPH::Quat::sRotation(JPH::Vec3::sAxisX(), b.tilt);
        bodies.CreateAndAddBody(
            JPH::BodyCreationSettings(new JPH::BoxShape(JPH::Vec3(b.halfExtent[0], b.halfExtent[1], b.halfExtent[2])),
                                      JPH::RVec3(b.pos[0], b.pos[1], b.pos[2]), rot, JPH::EMotionType::Static,
                                      Layers::NON_MOVING),
            JPH::EActivation::DontActivate);
    }
    physics->OptimizeBroadPhase();

    const JPH::NarrowPhaseQuery& query = physics->GetNarrowPhaseQuery();
    const JPH::BodyLockInterface& locks = physics->GetBodyLockInterfaceNoLock();

    std::FILE* dump = dumpPath ? std::fopen(dumpPath, "w") : nullptr;
    Fnv1a64 all, rayHash, sphereHash;
    QueryStats rayStats, sphereStats;
    std::vector<Hit> hits;

    auto finishQuery = [&](char kind, int index, Fnv1a64& category, QueryStats& stats) {
        std::sort(hits.begin(), hits.end());
        Fnv1a64 q;
        q.u32(uint32_t(index));
        q.u32(uint32_t(hits.size()));
        for (const Hit& h : hits) {
            h.hashInto(q);
            if (h.fraction != h.fraction) ++stats.nan;
            if (h.body != terrainId.GetIndexAndSequenceNumber()) ++stats.boxHits;
        }
        stats.hits += int(hits.size());
        for (Fnv1a64* f : {&all, &category}) {
            f->u32(uint32_t(index));
            f->u32(uint32_t(hits.size()));
            for (const Hit& h : hits) h.hashInto(*f);
        }
        if (dump) std::fprintf(dump, "%c %4d hits=%llu %016llx\n", kind, index, (unsigned long long)hits.size(),
                               (unsigned long long)q.h);
    };

    // --- 1000 ray casts ------------------------------------------------------------------------
    Rng rng(0x2A7Cull);
    constexpr int kRays = 1000, kSpheres = 1000;
    for (int i = 0; i < kRays; ++i) {
        const bool horizontal = (i % 5) == 4;  // every fifth ray skims low to find the boxes
        JPH::RVec3 origin(rng.range(-55.0f, 55.0f), horizontal ? rng.range(1.0f, 6.0f) : rng.range(8.0f, 30.0f),
                          rng.range(-55.0f, 55.0f));
        JPH::Vec3 dir(rng.range(-1.0f, 1.0f), horizontal ? rng.range(-0.1f, 0.1f) : rng.range(-1.0f, -0.05f),
                      rng.range(-1.0f, 1.0f));
        const JPH::RRayCast ray(origin, dir.Normalized() * 150.0f);
        JPH::RayCastSettings settings;
        JPH::AllHitCollisionCollector<JPH::CastRayCollector> collector;
        query.CastRay(ray, settings, collector);
        hits.clear();
        for (const JPH::RayCastResult& r : collector.mHits) {
            JPH::Vec3 n = JPH::Vec3::sZero();
            JPH::BodyLockRead lock(locks, r.mBodyID);
            if (lock.Succeeded())
                n = lock.GetBody().GetWorldSpaceSurfaceNormal(r.mSubShapeID2, ray.GetPointOnRay(r.mFraction));
            hits.push_back({r.mFraction, r.mBodyID.GetIndexAndSequenceNumber(), r.mSubShapeID2.GetValue(),
                            {bits(n.GetX()), bits(n.GetY()), bits(n.GetZ()), 0, 0, 0, 0, 0}});
        }
        finishQuery('R', i, rayHash, rayStats);
    }

    // --- 1000 sphere casts -----------------------------------------------------------------------
    const JPH::RefConst<JPH::Shape> spheres[4] = {new JPH::SphereShape(0.25f), new JPH::SphereShape(0.5f),
                                                  new JPH::SphereShape(1.0f), new JPH::SphereShape(1.5f)};
    for (int i = 0; i < kSpheres; ++i) {
        const JPH::Shape* sphere = spheres[rng.next() % 4];
        const bool horizontal = (i % 5) == 4;
        JPH::RVec3 start(rng.range(-55.0f, 55.0f), horizontal ? rng.range(1.0f, 6.0f) : rng.range(5.0f, 25.0f),
                         rng.range(-55.0f, 55.0f));
        JPH::Vec3 dir(rng.range(-1.0f, 1.0f), horizontal ? rng.range(-0.1f, 0.1f) : rng.range(-1.0f, -0.05f),
                      rng.range(-1.0f, 1.0f));
        const JPH::RShapeCast cast = JPH::RShapeCast::sFromWorldTransform(
            sphere, JPH::Vec3::sOne(), JPH::RMat44::sTranslation(start), dir.Normalized() * 40.0f);
        JPH::ShapeCastSettings settings;
        JPH::AllHitCollisionCollector<JPH::CastShapeCollector> collector;
        query.CastShape(cast, settings, JPH::RVec3::sZero(), collector);
        hits.clear();
        for (const JPH::ShapeCastResult& r : collector.mHits) {
            const JPH::Vec3 n = (-r.mPenetrationAxis).NormalizedOr(JPH::Vec3::sZero());
            hits.push_back({r.mFraction, r.mBodyID2.GetIndexAndSequenceNumber(), r.mSubShapeID2.GetValue(),
                            {bits(n.GetX()), bits(n.GetY()), bits(n.GetZ()), bits(r.mContactPointOn2.GetX()),
                             bits(r.mContactPointOn2.GetY()), bits(r.mContactPointOn2.GetZ()), bits(r.mPenetrationDepth),
                             r.mIsBackFaceHit ? 1u : 0u}});
        }
        finishQuery('S', i, sphereHash, sphereStats);
    }
    if (dump) std::fclose(dump);

    std::printf("jolt: version_id_ok=%d bodies=%u mesh_tris=%d mesh_state_bytes=%llu mesh_state_hash=0x%016llx\n",
                versionOk ? 1 : 0, physics->GetNumBodies(), mesh.triangleCount(), (unsigned long long)meshState.size(),
                (unsigned long long)meshHash.h);
    std::printf("jolt: rays=%d ray_hits=%d ray_box_hits=%d ray_hash=0x%016llx\n", kRays, rayStats.hits,
                rayStats.boxHits, (unsigned long long)rayHash.h);
    std::printf("jolt: sphere_casts=%d sphere_hits=%d sphere_box_hits=%d sphere_hash=0x%016llx\n", kSpheres,
                sphereStats.hits, sphereStats.boxHits, (unsigned long long)sphereHash.h);
    std::printf("JOLT_QUERY_HASH=0x%016llx\n", (unsigned long long)all.h);

    if (rayStats.hits == 0 || sphereStats.hits == 0 || rayStats.boxHits == 0 || sphereStats.boxHits == 0) {
        std::printf("jolt: FAIL a query category has no hits (terrain or boxes missed)\n");
        ++failures;
    }
    if (rayStats.nan + sphereStats.nan != 0) {
        std::printf("jolt: FAIL NaN fractions\n");
        ++failures;
    }

    delete physics;
    JPH::UnregisterTypes();
    delete JPH::Factory::sInstance;
    JPH::Factory::sInstance = nullptr;
    return failures;
}

}  // namespace s0
