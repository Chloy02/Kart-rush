// Spike S1 - implementation B: our own CastShape collide-and-slide loop. No hidden state:
// every input is the kart pose + displacement, every query result is sorted by a total order.
#include "sweep.h"

#include <algorithm>

namespace s1 {

Vec3 clipToPlanes(Vec3 v, const Vec3* n, int count)
{
    const float eps = 1.0e-6f;
    auto ok = [&](Vec3 c) {
        for (int k = 0; k < count; ++k)
            if (c.Dot(n[k]) < -eps) return false;
        return true;
    };
    if (ok(v)) return v;
    for (int i = 0; i < count; ++i) { // slide along one plane
        float d = v.Dot(n[i]);
        if (d >= 0.0f) continue;
        Vec3 c = v - n[i] * d;
        if (ok(c)) return c;
    }
    for (int i = 0; i < count; ++i) // slide along a crease of two planes
        for (int j = i + 1; j < count; ++j) {
            Vec3 dir = n[i].Cross(n[j]);
            float len = dir.Length();
            if (len < 1.0e-4f) continue;
            dir = dir / len;
            Vec3 c = dir * v.Dot(dir);
            if (ok(c)) return c;
        }
    return Vec3::sZero(); // boxed in
}

namespace {

constexpr int kIterations = 3;     // ADR-003: at most 3 collide-and-slide iterations
constexpr float kSkin = 0.01f;     // keep this far from surfaces after a hit (m)
constexpr float kPenTolerance = 0.001f;

class SweepOwn final : public ArenaSweep {
public:
    SweepOwn(Arena& arena, const HandlingDef& def) : mArena(arena), mDef(def) {}
    const char* name() const override { return "B-own-castshape"; }
    bool hasHiddenState() const override { return false; }
    size_t saveKart(int, uint8_t*, size_t) const override { return 0; }
    void restoreKart(int, const uint8_t*, size_t) override {}
    void canonicalise(int, Vec3, Quat) override {}
    void resetKart(int, Vec3, Quat) override {}

    void sweep(int, Vec3 pos, Quat rot, Vec3 disp, SweepOut& out) override
    {
        out.numContacts = 0;
        out.hitOverflow = 0;
        out.activeContacts = 0;
        out.maxHitsExceeded = false;
        out.dupKeys = 0;
        const JPH::Shape* shape = mArena.chassisShape();
        Vec3 planes[kMaxSweepContacts];
        int np = 0;
        auto addPlane = [&](const Hit& h) {
            for (int i = 0; i < np; ++i)
                if (planes[i].Dot(h.normal) > 0.9995f) return; // same plane already
            if (np == kMaxSweepContacts) return;
            planes[np] = h.normal;
            out.contacts[np] = SweepContact{h.normal, h.body, h.subShape};
            ++np;
        };

        Vec3 p = pos;
        Vec3 remaining = disp;
        HitList hl;
        for (int iter = 0; iter < kIterations; ++iter) {
            float len = remaining.Length();
            if (len < 1.0e-6f) break;
            mArena.castShape(shape, rot, p, remaining, hl, /*backFaces*/ true);
            out.hitOverflow += hl.overflow;
            out.activeContacts = std::max(out.activeContacts, hl.count + hl.overflow);
            const Hit* h = nullptr;
            for (int i = 0; i < hl.count; ++i)
                if (hl.hits[i].normal.Dot(remaining) < 0.0f) { h = &hl.hits[i]; break; } // first blocking hit
            if (h == nullptr) {
                p += remaining;
                remaining = Vec3::sZero();
                break;
            }
            Vec3 dir = remaining / len;
            float cosA = -dir.Dot(h->normal);
            float travel = h->fraction * len - kSkin / std::max(cosA, 0.1f);
            if (travel < 0.0f) travel = 0.0f;
            p += dir * travel;
            remaining = dir * (len - travel);
            addPlane(*h);
            remaining = clipToPlanes(remaining, planes, np);
        }
        // Leftover motion after the last iteration is dropped: never move unswept.

        // Recover from overlap that did not come from this sweep (rotation, kart pushes, quantisation).
        for (int pass = 0; pass < 3; ++pass) {
            mArena.collideShape(shape, rot, p, 0.0f, hl, /*internalEdgeRemoval*/ true, /*backFaces*/ true);
            out.hitOverflow += hl.overflow;
            const Hit* deepest = nullptr;
            for (int i = 0; i < hl.count; ++i)
                if (hl.hits[i].depth > kPenTolerance && (deepest == nullptr || hl.hits[i].depth > deepest->depth))
                    deepest = &hl.hits[i];
            if (deepest == nullptr) break;
            p += deepest->normal * deepest->depth;
            addPlane(*deepest);
        }
        out.pos = p;
        out.numContacts = np;
    }

private:
    Arena& mArena;
    HandlingDef mDef;
};

} // namespace

std::unique_ptr<ArenaSweep> makeSweepOwn(Arena& arena, const HandlingDef& def)
{
    return std::make_unique<SweepOwn>(arena, def);
}

} // namespace s1
