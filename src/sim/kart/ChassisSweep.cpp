// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Phase 3 of the tick (ADR-003): the chassis swept through the arena, our own collide-and-slide, ported from spike S1's
// sweep_own.cpp. It keeps no state between calls: the answer is a function of the pose, the displacement and the
// arena, and every query it makes comes back in a total order (PhysicsWorld sorts them), so no peer and no
// broadphase tree can show through. That is why ADR-003 replaced Jolt's CharacterVirtual, whose hidden contact list
// would have to be saved and restored with every rollback snapshot.
//
// The sweep has two stages. First up to three casts: take the first hit that blocks the move, stop a skin short of it,
// and clip what is left against every plane met so far, so the kart slides along walls and creases. Then overlap
// recovery, for penetration that did not come from this move (a rotation, a push from another kart, quantisation).
#include "core/FpEnv.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/Phases.hpp"
#include "sim/world/Geometry.hpp"
#include "sim/world/PhysicsWorld.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace kr::sim {

namespace {

constexpr int kMaxCasts = 3;             // ADR-003: at most 3 collide-and-slide iterations
constexpr int kMaxRecoveryPasses = 3;    // overlap-recovery passes after the casts
constexpr float kSkin = 0.01f;           // m: how far from a surface a blocked move stops
constexpr float kMinBlockingCos = 0.1f;  // a graze is not allowed to stop the kart further than skin / 0.1 short
constexpr float kMinMove = 1.0e-6f;      // m: a move shorter than this is not cast
constexpr float kPenTolerance = 0.001f;  // m: overlap this shallow is left alone
constexpr float kSamePlaneDot = 0.9995f; // contacts whose normals agree this closely are one plane

// What the sweep has met so far: its planes, in the order found, which is the order the response applies them in.
class ContactPlanes {
  public:
    // Adds the hit's plane unless it repeats one already held (the same wall met by the next cast, or by recovery) or
    // the list is full.
    void add(const QueryHit& hit)
    {
        for (int i = 0; i < count_; ++i) {
            if (core::dot(normals_[static_cast<size_t>(i)], hit.normal) > kSamePlaneDot) {
                return;
            }
        }
        if (count_ == kMaxSweepContacts) {
            return;
        }
        normals_[static_cast<size_t>(count_)] = hit.normal;
        contacts_[static_cast<size_t>(count_)] = SweepContact{hit.normal, hit.body, hit.subShape};
        ++count_;
    }

    [[nodiscard]] std::span<const core::Vec3> normals() const
    {
        return std::span{normals_}.first(static_cast<size_t>(count_));
    }

    void copyTo(SweepResult& out) const
    {
        out.contacts = contacts_;
        out.contactCount = count_;
    }

  private:
    std::array<core::Vec3, kMaxSweepContacts> normals_{};
    std::array<SweepContact, kMaxSweepContacts> contacts_{};
    int count_ = 0;
};

class ArenaSweeper final : public ChassisSweeper {
  public:
    explicit ArenaSweeper(const PhysicsWorld& world) : world_(world) {}

    [[nodiscard]] SweepResult sweep(core::Vec3 from, core::Quat rotation, core::Vec3 displacement) const override
    {
        assert(core::simFpStateActive());
        SweepResult result;
        // No body anywhere near the move (most ticks of a kart on its wheels, and most separations): every cast and
        // overlap below would find nothing, so the answer is what they give then, to the bit: the whole move, unless it
        // is too short or not finite (castAndSlide's first test), and no contacts. ADR-003's first cost lever.
        if (!world_.mayTouchBodies(QueryShape::Chassis, rotation, from, displacement)) {
            result.position = from;
            const float len = core::length(displacement);
            if (std::isfinite(len) && len >= kMinMove) {
                result.position += displacement;
            }
            return result;
        }
        ContactPlanes planes;
        HitList hits;
        core::Vec3 position = from;

        castAndSlide(rotation, displacement, position, planes, result, hits);
        recoverFromOverlap(rotation, position, planes, result, hits);

        result.position = position;
        planes.copyTo(result);
        return result;
    }

  private:
    // Up to kMaxCasts casts of the chassis along what is left of the move. A cast's hits are sorted by (fraction, body,
    // subShape), so the first blocking hit is the same on every peer. Whatever motion is left after the last cast is
    // dropped: the kart never moves unswept.
    void castAndSlide(core::Quat rotation, core::Vec3 displacement, core::Vec3& position, ContactPlanes& planes,
                      SweepResult& result, HitList& hits) const
    {
        core::Vec3 remaining = displacement;
        for (int cast = 0; cast < kMaxCasts; ++cast) {
            const float len = core::length(remaining);
            // Not finite, or too short to be worth a cast: the move ends here. A NaN or infinite displacement is
            // dropped instead of poisoning the position, and drops the same way on every peer.
            if (!std::isfinite(len) || len < kMinMove) {
                break;
            }
            // Back faces on: a chassis that starts inside a one-sided mesh, or meets a closed one from behind, must
            // still be stopped.
            world_.castShape(QueryShape::Chassis, rotation, position, remaining, true, hits);
            result.hitOverflow += hits.overflow;

            const QueryHit* blocking = nullptr;
            for (int i = 0; i < hits.count; ++i) {
                if (core::dot(hits.hits[static_cast<size_t>(i)].normal, remaining) < 0.0f) {
                    blocking = &hits.hits[static_cast<size_t>(i)];
                    break;
                }
            }
            if (blocking == nullptr) {
                position += remaining;
                return;
            }

            const core::Vec3 dir = remaining / len;
            const float cosIncidence = -core::dot(dir, blocking->normal);
            // The skin is measured along the move, so a shallow approach stops further short than a head-on one; the
            // floor on the cosine bounds that. A chassis that starts inside the surface (fraction 0) does not move
            // back.
            const float shortBy = kSkin / std::max(cosIncidence, kMinBlockingCos);
            const float travel = std::max(0.0f, blocking->fraction * len - shortBy);
            position += dir * travel;
            remaining = dir * (len - travel);
            planes.add(*blocking);
            remaining = clipToPlanes(remaining, planes.normals());
        }
    }

    // Up to kMaxRecoveryPasses overlap queries; each pushes the chassis out along its deepest overlap when that is
    // deeper than kPenTolerance. collideShape stores its hits by (body, subShape), so the deepest is found by a scan
    // with a strict >, which makes the first maximum in that order win a tie, as in S1.
    void recoverFromOverlap(core::Quat rotation, core::Vec3& position, ContactPlanes& planes, SweepResult& result,
                            HitList& hits) const
    {
        for (int pass = 0; pass < kMaxRecoveryPasses; ++pass) {
            world_.collideShape(QueryShape::Chassis, rotation, position, true, hits);
            result.hitOverflow += hits.overflow;

            const QueryHit* deepest = nullptr;
            for (int i = 0; i < hits.count; ++i) {
                const QueryHit& hit = hits.hits[static_cast<size_t>(i)];
                // An overlap hit's fraction is 0, so only the depth tells them apart.
                if (hit.depth > kPenTolerance && (deepest == nullptr || hit.depth > deepest->depth)) {
                    deepest = &hit;
                }
            }
            if (deepest == nullptr) {
                return;
            }
            position += deepest->normal * deepest->depth;
            planes.add(*deepest);
        }
    }

    // Borrowed: the world outlives the sweeper (Task 16's StepContext holds both for the same span).
    const PhysicsWorld& world_;
};

} // namespace

// The world's chassis shape already comes from the HandlingDef it was built with, so the sweep needs nothing from it.
std::unique_ptr<ChassisSweeper> makeArenaSweeper(const PhysicsWorld& world, const HandlingDef& /*h*/)
{
    return std::make_unique<ArenaSweeper>(world);
}

void applyArenaSweep(const ChassisSweeper& sweeper, const HandlingDef& h, KartState& kart, const KartScratch& scratch,
                     StepDiagnostics& diag)
{
    assert(core::simFpStateActive());
    const SweepResult result = sweeper.sweep(scratch.startPosition, kart.orientation, scratch.displacement);
    diag.hitOverflow += static_cast<uint32_t>(std::max(0, result.hitOverflow));
    kart.position = result.position;
    respondToArenaContacts(h, kart, result, true);
    // Consecutive ticks against a wall, from this tick's kWallContact (driveKart rewrote the flags at the start of the
    // tick). It saturates: a kart pinned for 18 minutes must not wrap to 0 and look free.
    if ((kart.flags & kWallContact) != 0) {
        kart.wallTicks = static_cast<uint16_t>(std::min<uint32_t>(uint32_t{kart.wallTicks} + 1u, UINT16_MAX));
    } else {
        kart.wallTicks = 0;
    }
}

} // namespace kr::sim
