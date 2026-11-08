// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The arena as a Jolt static world, and the only queries the simulation makes of it (ADR-001, ADR-002 rule 2). Jolt
// stays behind this header: every type here is ours.
//
// Two things make a query's answer depend on the geometry alone. The bodies are created in `ArenaDef::parts` order, so
// every peer's BodyIDs, and so every sort key, are the same. And the results are never kept in the order Jolt found
// them, which depends on the broadphase tree: a cast is sorted by (fraction, body, subShape) and an overlap list is
// the 48 deepest, stored by (body, subShape). Nothing here steps Jolt: no PhysicsSystem::Update, no job system, and
// the world holds no dynamic body.
//
// A PhysicsWorld belongs to the thread that built it. Its queries read only that world's own state, so two worlds on
// two threads never touch each other; a query from any other thread still answers but is counted and logged.
#pragma once

#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/SimTypes.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/world/ArenaDef.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <span>

namespace kr::sim {

struct QueryHit {
    // A cast's hit, as a fraction of the displacement: 0 when the shape starts inside the geometry. An overlap's is 0.
    float fraction = 0;
    uint32_t body = 0;     // the BodyID's index and sequence number: creation order, so the same on every peer
    uint32_t subShape = 0; // the triangle (or box) within the body
    core::Vec3 normal;     // points from the arena towards the query shape
    core::Vec3 point;      // the contact point on the arena
    float depth = 0;       // how far the shapes interpenetrate, when they do (0 or more)
};

inline constexpr int kMaxQueryHits = 48;

// A query's hits, in the order its function documents. `overflow` counts the hits that did not fit. Entries from
// `count` on are not results: they keep whatever an earlier query left there.
struct HitList {
    std::array<QueryHit, kMaxQueryHits> hits{};
    int count = 0;
    int overflow = 0;
};

// Chassis: a capsule along the local Z axis (radius and half length from HandlingDef). Wheel: a sphere.
enum class QueryShape : uint8_t { Chassis, Wheel };

struct WorldBuildOptions {
    bool optimizeBroadPhase = true;
    // Tests only (S1's ArenaOptions): leaves the broadphase as a different tree, by adding and removing decoy bodies
    // and not optimising it, with the same arena bodies and BodyIDs. A perturbed world must answer every query as an
    // ordinary one does.
    bool perturbBroadPhase = false;
};

class PhysicsWorld {
  public:
    // Builds the arena's bodies and opens a ScopedSimFpState for it, so the caller's MXCSR neither changes the world
    // nor is changed by it. The calling thread becomes the owner.
    PhysicsWorld(const ArenaDef& arena, const HandlingDef& handling, WorldBuildOptions options = {});
    ~PhysicsWorld();
    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;
    PhysicsWorld(PhysicsWorld&&) = delete;
    PhysicsWorld& operator=(PhysicsWorld&&) = delete;

    // The queries below are hot-path internals: they assert core::simFpStateActive() rather than set it, so a test or
    // tool that calls one holds a ScopedSimFpState (the assert is live in the Debug and ASan builds). `rot` must be a
    // unit quaternion. A NaN or infinity in the question (or a sphere radius that is not positive) gives no hits, the
    // same on every peer, and never reaches Jolt; a zero displacement is a cast that finds only what it starts in.

    // Sweeps `s`, posed at (rot, pos), along `displacement`. Every hit, sorted by (fraction, body, subShape), none
    // dropped unless there are more than 48: then the cap keeps the smallest keys and `overflow` counts the rest.
    // `backFaces` also reports triangles whose back face the shape meets. With it off, Jolt drops a hit on a convex
    // body when the contact normal opposes the cast direction, so a shape that starts inside one may or may not report
    // it. Whenever a hit is reported for a shape that starts overlapping, its `fraction` is exactly 0.
    void castShape(QueryShape s, core::Quat rot, core::Vec3 pos, core::Vec3 displacement, bool backFaces,
                   HitList& out) const;

    // A castShape with a sphere of any radius. The first 8 distinct radii are cached; beyond that (and on a thread
    // other than the owner's) the sphere is made for the one query, which gives the same answer, only slower.
    void castSphere(float radius, core::Vec3 pos, core::Vec3 displacement, HitList& out) const;

    // The overlaps of `s` at (rot, pos): up to the 48 deepest (ties: lower body, then lower subShape), stored by
    // (body, subShape) so that no order of discovery shows. `overflow` counts the shallower ones left out. Internal
    // edges between a mesh's triangles are removed, so a flat floor does not push back along its seams.
    void collideShape(QueryShape s, core::Quat rot, core::Vec3 pos, bool backFaces, HitList& out) const;

    // The deepest overlap of the chassis over every triangle it touches, 0 if it touches none. It does not remove
    // internal edges, so it can serve as a measurement independent of collideShape (tests and tools).
    [[nodiscard]] float chassisPenetration(core::Quat rot, core::Vec3 pos) const;

    // The arena's bodies, without any decoys.
    [[nodiscard]] int bodyCount() const;

    // The arena's spawn table, for kill-height respawns (Task 16).
    [[nodiscard]] const std::array<SpawnPoint, kMaxKarts>& spawns() const;

    // Diagnostic: an FNV-1a hash of (body, subShape) over every hit of every query, in the order Jolt found them,
    // before any sorting. Tests compare it between a world and its perturbed twin to show that the order did differ.
    [[nodiscard]] uint64_t rawArrivalOrderHash() const;

    // How many queries came from a thread other than the owner's: always 0 in a correct program.
    [[nodiscard]] uint64_t ownerThreadViolations() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// The overlap rule on its own, for its test: keeps the 48 deepest of `all` (ties: lower body, then lower subShape) and
// stores them by (body, subShape). `overflow` is how many were left out.
void keepDeepestSorted(std::span<const QueryHit> all, HitList& out);

} // namespace kr::sim
