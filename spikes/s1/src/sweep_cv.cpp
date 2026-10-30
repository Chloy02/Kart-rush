// Spike S1 - implementation A: Jolt CharacterVirtual per kart. KartState stays the source of truth:
// pos/rot/vel are written into the CV before every Update and read back after. The CV's own
// state (contacts, ground state) is saved/restored through a fixed-capacity StateRecorder.
#include "sweep.h"

#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/StateRecorder.h>

namespace s1 {

using namespace JPH;

namespace {

// StateRecorder over a caller-owned fixed buffer (no heap, unlike StateRecorderImpl's stringstream).
class FixedRecorder final : public StateRecorder {
public:
    FixedRecorder(uint8_t* buf, size_t cap, size_t size) : mBuf(buf), mCap(cap), mSize(size) {}
    void WriteBytes(const void* data, size_t n) override
    {
        if (mSize + n > mCap) { mFailed = true; return; }
        std::memcpy(mBuf + mSize, data, n);
        mSize += n;
    }
    void ReadBytes(void* data, size_t n) override
    {
        if (mRead + n > mSize) { mFailed = true; std::memset(data, 0, n); return; }
        std::memcpy(data, mBuf + mRead, n);
        mRead += n;
    }
    bool IsEOF() const override { return mRead >= mSize; }
    bool IsFailed() const override { return mFailed; }
    size_t size() const { return mSize; }

private:
    uint8_t* mBuf;
    size_t mCap;
    size_t mSize;
    size_t mRead = 0;
    bool mFailed = false;
};

class SweepCv final : public ArenaSweep {
public:
    SweepCv(Arena& arena, const HandlingDef& def) : mArena(arena), mDef(def)
    {
        Ref<CharacterVirtualSettings> s = new CharacterVirtualSettings();
        s->mShape = arena.chassisShape();
        s->mUp = Vec3::sAxisY();
        s->mMaxSlopeAngle = 0.0f;          // cos >= cNoMaxSlopeAngle: no steep-slope constraints (karts climb ramps)
        s->mMass = 0.0f;                   // never push ground bodies
        s->mMaxStrength = 0.0f;
        s->mBackFaceMode = EBackFaceMode::CollideWithBackFaces;
        s->mPredictiveContactDistance = def.cvPredictive;
        s->mMaxCollisionIterations = 3;    // ADR-003: at most 3 iterations
        s->mMaxConstraintIterations = 15;
        s->mCharacterPadding = def.cvPadding;
        s->mPenetrationRecoverySpeed = 1.0f;
        s->mEnhancedInternalEdgeRemoval = true;
        s->mMaxNumHits = (uint)def.cvMaxHits;
        // No mInnerBodyShape: an inner body would be a moving broadphase body (hidden mutable state).
        mSettings = s;
        for (int i = 0; i < kMaxKarts; ++i)
            mCv[i] = new CharacterVirtual(mSettings, RVec3(0, -500.0f, 0), Quat::sIdentity(), 0, &arena.system());
    }
    const char* name() const override { return "A-CharacterVirtual"; }
    bool hasHiddenState() const override { return true; }

    void sweep(int slot, Vec3 pos, Quat rot, Vec3 disp, SweepOut& out) override
    {
        CharacterVirtual& cv = *mCv[slot];
        cv.SetPosition(RVec3(pos));
        cv.SetRotation(rot);
        cv.SetLinearVelocity(disp * (1.0f / kDt));
        cv.Update(kDt, Vec3::sZero(), mBpFilter, mObjFilter, mBodyFilter, mShapeFilter, mArena.temp());
        out.pos = Vec3(cv.GetPosition());
        out.maxHitsExceeded = cv.GetMaxHitsExceeded();
        out.hitOverflow = 0;
        out.numContacts = 0;
        out.dupKeys = 0;
        const CharacterVirtual::ContactList& contacts = cv.GetActiveContacts();
        out.activeContacts = (int)contacts.size();
        for (size_t i = 0; i < contacts.size(); ++i) {
            const CharacterContact& c = contacts[i];
            if (i > 0 && contacts[i - 1].mBodyB == c.mBodyB && contacts[i - 1].mSubShapeIDB == c.mSubShapeIDB &&
                contacts[i - 1].mCharacterIDB == c.mCharacterIDB)
                ++out.dupKeys;
            if (!c.mHadCollision || out.numContacts == kMaxSweepContacts) continue;
            out.contacts[out.numContacts++] =
                SweepContact{c.mContactNormal, c.mBodyB.GetIndexAndSequenceNumber(), c.mSubShapeIDB.GetValue()};
        }
    }

    size_t saveKart(int slot, uint8_t* buf, size_t cap) const override
    {
        FixedRecorder rec(buf, cap, 0);
        mCv[slot]->SaveState(rec);
        S1_CHECK(!rec.IsFailed(), "CharacterVirtual state exceeds blob capacity");
        return rec.size();
    }
    void restoreKart(int slot, const uint8_t* buf, size_t n) override
    {
        FixedRecorder rec(const_cast<uint8_t*>(buf), n, n);
        mCv[slot]->RestoreState(rec);
        S1_CHECK(!rec.IsFailed() && rec.IsEOF(), "CharacterVirtual restore mismatch");
    }
    void canonicalise(int slot, Vec3 pos, Quat rot) override
    {
        CharacterVirtual& cv = *mCv[slot];
        cv.SetPosition(RVec3(pos));
        cv.SetRotation(rot);
        cv.SetLinearVelocity(Vec3::sZero());
        cv.RefreshContacts(mBpFilter, mObjFilter, mBodyFilter, mShapeFilter, mArena.temp());
    }
    void resetKart(int slot, Vec3 pos, Quat rot) override { canonicalise(slot, pos, rot); }

private:
    Arena& mArena;
    HandlingDef mDef;
    RefConst<CharacterVirtualSettings> mSettings;
    Ref<CharacterVirtual> mCv[kMaxKarts];
    BroadPhaseLayerFilter mBpFilter;
    ObjectLayerFilter mObjFilter;
    BodyFilter mBodyFilter;
    ShapeFilter mShapeFilter;
};

} // namespace

std::unique_ptr<ArenaSweep> makeSweepCharacterVirtual(Arena& arena, const HandlingDef& def)
{
    return std::make_unique<SweepCv>(arena, def);
}

} // namespace s1
