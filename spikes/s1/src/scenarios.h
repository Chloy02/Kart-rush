// Spike S1 - scenario harness shared by s1_tests and s1_bench (test code: may use libm).
#pragma once

#include "quant.h"
#include "sim.h"

#include <memory>

namespace s1 {

enum class Impl { A_CV, B_Own };
inline const char* implName(Impl i) { return i == Impl::A_CV ? "A" : "B"; }

// Process-wide default handling (tests may override CharacterVirtual knobs from the command line).
HandlingDef& defaultDef();

struct Harness {
    std::unique_ptr<Arena> ownedArena;
    Arena* arena = nullptr;
    std::unique_ptr<ArenaSweep> sweep;
    World w;
    InputCmd in[kMaxKarts] = {};

    Harness(Impl impl, const HandlingDef& def = defaultDef(), ArenaOptions opt = {}, bool shareArena = true);
    void tick() { advance(w, in); }
    KartState& kart(int i) { return w.s.karts[i]; }
    void setInput(int i, float throttle, float steer)
    {
        in[i].throttle = (int8_t)(throttle * 127.0f);
        in[i].steer = (int8_t)(steer * 127.0f);
    }
};

// Snapshot = quantised world + hidden per-kart blobs (A only).
struct Snapshot {
    uint8_t q[kQuantCap];
    size_t qn = 0;
    uint8_t blob[kMaxKarts][kHiddenBlobCap];
    size_t blobN[kMaxKarts] = {};
    int32_t tick = -1;
};
// Takes the snapshot at the current (even) tick: quantises live state first (ADR-004).
void takeSnapshot(World& w, Snapshot& snap);
// Restores into a POISONED world state (0xCD) so any field missed by dequantise shows up.
void restoreSnapshot(World& w, const Snapshot& snap, bool restoreHidden);

// Helpers for metrics (test-only maths).
float tiltDeg(const KartState& k);
float planarSpeed(const KartState& k);
float speed(const KartState& k);
Vec3 pos(const KartState& k);
Vec3 vel(const KartState& k);

// Deterministic pseudo-random input stream (tests only).
struct InputGen {
    uint32_t s;
    InputCmd next(InputCmd prev);
};


// Mixed scenario (8 karts with herded random inputs + bouncing entities), shared by tests and bench.
// Site 0: open floor (kart-vs-kart heavy). Site 1: railed bridge deck (chassis-vs-arena heavy).
extern int gSite;
const char* siteName();
Vec3 siteCentre();
struct Mixed {
    InputGen gen[kMaxKarts];
    InputCmd last[kMaxKarts] = {};
};
void setupMixed(Harness& h, int numEntities);
void mixedInputs(Harness& h, Mixed& m, InputCmd* out);
void initMixedGen(Mixed& m);

} // namespace s1
