// Spike S1 - the phase-major kart step (ADR-003) and world driver.
#pragma once

#include "sweep.h"

namespace s1 {

// Diagnostics: never part of the simulated state, never read by the step.
struct Diag {
    int64_t cvMaxHitsExceeded = 0;
    int64_t cvDupKeys = 0;
    int64_t hitOverflow = 0;
    int64_t bumps = 0;
    int64_t kartContacts = 0;
    int64_t tunnelFixes = 0;        // pairs resolved with the swept (TOI) normal
    int maxActiveContacts = 0;      // max sweep contacts seen in one query
    float maxPairPenAfter = 0.0f;   // residual kart-kart penetration after phase 4, this tick
};

struct World {
    HandlingDef def;
    Arena* arena = nullptr;
    ArenaSweep* sweep = nullptr;
    WorldState s{};
    bool quantise = true;            // ADR-004: live state := dequantise(quantise(state)) on even ticks
    bool canonicaliseHidden = false; // rebuild hidden sweep state from KartState at snapshot ticks
    int32_t quantisedAtTick = -1;    // driver flag: state already equals a dequantised snapshot at this tick
    Diag diag;
};

void worldInit(World& w, const HandlingDef& def, Arena* arena, ArenaSweep* sweep);
float restCompression(const HandlingDef& def);
float rideHeight(const HandlingDef& def); // chassis centre height above flat ground at rest
int spawnKart(World& w, Vec3 pos, float yawRad, float speed, int boostTicks = 0);
void placeKart(World& w, int slot, Vec3 pos, float yawRad, float speed, int boostTicks);
int spawnEntity(World& w, EntityKind kind, int owner, Vec3 pos, Vec3 vel, float radius, int ticks, int damage);

// Snapshot tick (ADR-004). Writes the quantised packet if out != nullptr.
size_t snapshotTick(World& w, uint8_t* out = nullptr, size_t cap = 0);
// Phase-major step; inputs[kMaxKarts] indexed by kart slot.
void step(World& w, const InputCmd* inputs);
// One tick as server and client both run it: snapshot quantisation on even ticks, then step.
void advance(World& w, const InputCmd* inputs);

// Serialised state (explicit fields) and hashes.
size_t serialiseWorld(const WorldState& s, uint8_t* buf, size_t cap);
size_t serialiseKart(const KartState& k, uint8_t* buf, size_t cap);
uint64_t hashState(const World& w);  // WorldState only
uint64_t hashHidden(const World& w); // hidden sweep state (A: CharacterVirtual blobs)
uint64_t hashFull(const World& w);   // both

// Capsule helpers shared with tests.
void kartSegment(const HandlingDef& d, const KartState& k, Vec3& a, Vec3& b);
float segSegClosest(Vec3 p1, Vec3 q1, Vec3 p2, Vec3 q2, Vec3& c1, Vec3& c2, float* sOut = nullptr);
float kartPairPenetration(const HandlingDef& d, const KartState& a, const KartState& b);

} // namespace s1
