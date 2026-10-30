// Spike S1 - static arena in Jolt (ADR-002): bodies created in a fixed order, queries return
// results sorted by a total order (fraction, BodyID, SubShapeID), never in broadphase order.
#pragma once

#include "state.h"

#include <Jolt/Core/Reference.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>

#include <memory>

namespace JPH {
class PhysicsSystem;
class TempAllocatorImpl;
class BroadPhaseLayerInterface;
class ObjectVsBroadPhaseLayerFilter;
class ObjectLayerPairFilter;
} // namespace JPH

namespace s1 {

void joltInitOnce();

// Layout of the test arena (x east, y up, z north). All numbers in metres.
namespace layout {
constexpr float kStripX0 = 0.0f, kStripX1 = 80.0f;
constexpr float kControlZ = 0.0f;                 // coarse floor lane
constexpr float kSeamZ0 = 16.0f, kSeamZ1 = 24.0f;   // fine-triangle strip (one MeshShape)
constexpr float kSliverZ0 = 36.0f, kSliverZ1 = 44.0f; // jittered sliver triangles (one MeshShape)
constexpr float kTileZ0 = 56.0f, kTileZ1 = 64.0f;   // separate 1 m box tiles (cross-body seams)
constexpr float kRampZ[3] = {84.0f, 104.0f, 124.0f};
constexpr float kRampDeg[3] = {15.0f, 25.0f, 35.0f};
constexpr float kRampX0 = 40.0f, kRampLen = 6.0f, kRampHalfW = 4.0f;
constexpr float kBridgeX0 = 20.0f, kBridgeX1 = 100.0f, kBridgeZ0 = -43.0f, kBridgeZ1 = -37.0f;
constexpr float kBridgeTop = 3.0f, kBridgeThick = 0.3f;
constexpr float kRailThick = 0.2f, kRailHeight = 1.0f;
constexpr float kLedgeX0 = 20.0f, kLedgeX1 = 60.0f, kLedgeZ0 = -120.0f, kLedgeZ1 = -80.0f, kLedgeTop = 1.0f;
constexpr float kWallX0 = -20.0f, kWallX1 = 140.0f, kWallFaceZ = -159.0f, kWallHeight = 3.0f; // single box
constexpr float kSegWallFaceZ = -199.0f; // wall of abutting 2 m box segments
constexpr float kMeshWallFaceZ = -239.0f; // wall made of a fine triangle mesh
constexpr float kOpenX = -120.0f;          // open area centre x for pile-up / head-on / drop
constexpr float kDenseX0 = -64.0f, kDenseZ0 = 136.0f, kDenseSize = 4.0f, kDenseCell = 0.025f; // dense bumpy patch, 4 mesh bodies
constexpr float kCornerX = 140.0f; // end wall at the +x end of the long wall: concave inside corner
} // namespace layout

struct ArenaOptions {
    bool optimizeBroadPhase = true;
    bool perturbBroadPhase = false; // add+remove dummy bodies and skip optimisation: different tree, same bodies
};

// A query hit with a total-order sort key.
struct Hit {
    float fraction;      // cast: [0,1]; collide: -depth (sort key: deepest first)
    uint32_t body;       // BodyID index+sequence
    uint32_t subShape;   // SubShapeID of the arena shape
    Vec3 normal;         // surface normal pointing from the arena towards the query shape
    Vec3 point;          // contact point on the arena
    float depth;         // penetration depth (>0 penetrating)
};

constexpr int kMaxHits = 48;
struct HitList {
    Hit hits[kMaxHits];
    int count = 0;
    int overflow = 0;    // hits dropped (largest keys); selection stays order-independent
};

inline bool hitLess(const Hit& a, const Hit& b)
{
    if (a.fraction != b.fraction) return a.fraction < b.fraction;
    if (a.body != b.body) return a.body < b.body;
    return a.subShape < b.subShape;
}

// Raw (pre-sort) arrival order of query hits - diagnostics only, proves broadphase perturbation works.
struct QueryStats {
    uint64_t rawOrderHash = 1469598103934665603ull;
    uint64_t outOfOrder = 0;  // hits that arrived before a hit with a smaller sort key
    uint64_t hits = 0;
};
QueryStats& queryStats();

class Arena {
public:
    explicit Arena(const HandlingDef& def, ArenaOptions opt = {});
    ~Arena();
    Arena(const Arena&) = delete;
    Arena& operator=(const Arena&) = delete;

    JPH::PhysicsSystem& system() { return *mSystem; }
    JPH::TempAllocatorImpl& temp() { return *mTemp; }
    const JPH::Shape* chassisShape() const { return mChassis.GetPtr(); }
    const JPH::Shape* wheelShape() const { return mWheel.GetPtr(); }
    const JPH::Shape* sphereShape(float radius);
    int numBodies() const { return mNumBodies; }
    JPH::BodyID wallBody() const { return mWallBody; }

    // All hits of a shape cast, sorted by (fraction, body, subshape).
    void castShape(const JPH::Shape* shape, Quat rot, Vec3 pos, Vec3 displacement, HitList& out, bool backFaces = false);
    // All overlaps (penetration depth > -maxSeparation), sorted by (-depth, body, subshape).
    void collideShape(const JPH::Shape* shape, Quat rot, Vec3 pos, float maxSeparation, HitList& out,
                      bool internalEdgeRemoval = true, bool backFaces = false);
    // Deepest penetration of the chassis at a pose (independent measurement used for A and B alike).
    float chassisPenetration(Quat rot, Vec3 pos);

private:
    void build();
    JPH::BodyID addStatic(const JPH::Shape* shape, Vec3 pos, Quat rot = Quat::sIdentity());

    HandlingDef mDef;
    ArenaOptions mOpt;
    std::unique_ptr<JPH::BroadPhaseLayerInterface> mBpLayers;
    std::unique_ptr<JPH::ObjectVsBroadPhaseLayerFilter> mObjVsBp;
    std::unique_ptr<JPH::ObjectLayerPairFilter> mObjPair;
    std::unique_ptr<JPH::PhysicsSystem> mSystem;
    std::unique_ptr<JPH::TempAllocatorImpl> mTemp;
    JPH::RefConst<JPH::Shape> mChassis;
    JPH::RefConst<JPH::Shape> mWheel;
    JPH::RefConst<JPH::Shape> mSpheres[4];
    float mSphereRadii[4] = {0, 0, 0, 0};
    int mNumBodies = 0;
    JPH::BodyID mWallBody;
};

} // namespace s1
