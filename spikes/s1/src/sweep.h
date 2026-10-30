// Spike S1 - arena sweep behind one interface (ADR-003 phase 3):
//   A = Jolt CharacterVirtual (hidden per-kart state saved via StateRecorder)
//   B = our own CastShape collide-and-slide loop (no hidden state)
#pragma once

#include "arena.h"

#include <memory>

namespace s1 {

struct SweepContact {
    Vec3 normal;     // from arena towards kart
    uint32_t body;
    uint32_t subShape;
};

constexpr int kMaxSweepContacts = 8;
struct SweepOut {
    Vec3 pos;
    int numContacts = 0;
    SweepContact contacts[kMaxSweepContacts];
    // diagnostics
    bool maxHitsExceeded = false; // A: CharacterVirtual collector hit mMaxNumHits
    int dupKeys = 0;              // A: duplicate (body, subshape) keys in active contacts (unstable sort hazard)
    int hitOverflow = 0;          // B: hits dropped by the fixed-capacity sorted collector
    int activeContacts = 0;       // A: CharacterVirtual active contacts after Update; B: hits of last query
};

constexpr size_t kHiddenBlobCap = 4096;

class ArenaSweep {
public:
    virtual ~ArenaSweep() = default;
    virtual const char* name() const = 0;
    // Collide-and-slide the chassis at (pos, rot) along displacement.
    virtual void sweep(int slot, Vec3 pos, Quat rot, Vec3 displacement, SweepOut& out) = 0;
    // Hidden per-kart state for rollback snapshots. B has none (returns 0 bytes).
    virtual size_t saveKart(int slot, uint8_t* buf, size_t cap) const = 0;
    virtual void restoreKart(int slot, const uint8_t* buf, size_t n) = 0;
    // Make hidden state a pure function of the kart pose (A: reset + RefreshContacts). B: no-op.
    virtual void canonicalise(int slot, Vec3 pos, Quat rot) = 0;
    // (Re)spawn a kart slot.
    virtual void resetKart(int slot, Vec3 pos, Quat rot) = 0;
    virtual bool hasHiddenState() const = 0;
};

std::unique_ptr<ArenaSweep> makeSweepCharacterVirtual(Arena& arena, const HandlingDef& def);
std::unique_ptr<ArenaSweep> makeSweepOwn(Arena& arena, const HandlingDef& def);

// Clip a motion vector against contact planes (single plane, then creases, else zero).
Vec3 clipToPlanes(Vec3 v, const Vec3* normals, int count);

} // namespace s1
