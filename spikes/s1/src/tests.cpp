// Spike S1 - scenario tests. Each prints PASS/FAIL with measured values against ADR-003's S1
// criteria, for implementation A (CharacterVirtual) and B (own CastShape loop).
#include "scenarios.h"

#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace s1;

namespace {

int gPass = 0, gFail = 0;

void report(bool pass, const char* area, const char* test, Impl impl, const char* fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    std::printf("%s  %-10s %-34s [%s]  %s\n", pass ? "PASS" : "FAIL", area, test, implName(impl), buf);
    std::fflush(stdout);
    (pass ? gPass : gFail)++;
}
void info(const char* area, const char* test, Impl impl, const char* fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    std::printf("INFO  %-10s %-34s [%s]  %s\n", area, test, implName(impl), buf);
    std::fflush(stdout);
}

constexpr float kPi = 3.14159265f;
float yawOf(Vec3 dir) { return std::atan2(dir.GetX(), dir.GetZ()); } // fwd = (sin yaw, 0, cos yaw)

bool finiteKart(const KartState& k)
{
    for (float f : k.pos) if (!std::isfinite(f)) return false;
    for (float f : k.vel) if (!std::isfinite(f)) return false;
    for (float f : k.rot) if (!std::isfinite(f)) return false;
    return true;
}

// =============================== Handling (measurement tool) ===============================
void handling(Impl impl)
{
    HandlingDef def;
    float ride = rideHeight(def);
    // 0 -> 95% top speed
    float t95 = -1;
    {
        Harness h(impl);
        int k = spawnKart(h.w, Vec3(layout::kOpenX, ride, 0), 0, 0);
        h.setInput(k, 1, 0);
        for (int t = 0; t < 360 && t95 < 0; ++t) { h.tick(); if (speed(h.kart(k)) >= 0.95f * def.topSpeed) t95 = (t + 1) / 60.0f; }
    }
    // Braking distance from top speed
    float brakeDist = -1;
    {
        Harness h(impl);
        int k = spawnKart(h.w, Vec3(layout::kOpenX, ride, -60), 0, def.topSpeed);
        h.setInput(k, -1, 0);
        float z0 = h.kart(k).pos[2];
        for (int t = 0; t < 300; ++t) { h.tick(); if (h.kart(k).vel[2] < 0.25f) { brakeDist = h.kart(k).pos[2] - z0; break; } }
    }
    // Reverse top speed
    float revSpeed = 0;
    {
        Harness h(impl);
        int k = spawnKart(h.w, Vec3(layout::kOpenX, ride, 60), 0, 0);
        h.setInput(k, -1, 0);
        for (int t = 0; t < 300; ++t) { h.tick(); revSpeed = std::fmax(revSpeed, speed(h.kart(k))); }
    }
    // Turn radius and slip at full steer, holding a target speed
    float radius[2] = {0, 0}, slip[2] = {0, 0};
    const float speeds[2] = {10.0f, 20.0f};
    for (int s = 0; s < 2; ++s) {
        Harness h(impl);
        int k = spawnKart(h.w, Vec3(layout::kOpenX, ride, 0), 0, speeds[s]);
        double sumR = 0, sumSlip = 0;
        int n = 0;
        for (int t = 0; t < 240; ++t) {
            float v = speed(h.kart(k));
            h.setInput(k, v < speeds[s] ? 1.0f : 0.0f, 1.0f);
            h.tick();
            if (t >= 120) {
                const KartState& ks = h.kart(k);
                float yawRate = std::fabs(ks.angVel[1]);
                Vec3 f = Q(ks.rot).RotateAxisZ(), r = Q(ks.rot).RotateAxisX();
                float vf = std::fabs(vel(ks).Dot(f)), vs = std::fabs(vel(ks).Dot(r));
                if (yawRate > 1e-3f) { sumR += planarSpeed(ks) / yawRate; sumSlip += vs / (vs + vf + 1e-3f); ++n; }
            }
        }
        radius[s] = n ? (float)(sumR / n) : -1;
        slip[s] = n ? (float)(sumSlip / n) : -1;
    }
    bool ok0 = t95 >= 1.5f && t95 <= 2.0f;
    bool okRev = std::fabs(revSpeed / def.topSpeed - 0.6f) < 0.05f;
    report(ok0 && okRev, "handling", "0-top 1.5-2s, reverse ~60%", impl,
           "0->95%%top=%.2fs reverse=%.1fm/s(%.0f%%) brake20->0=%.1fm turnR@10=%.1fm @20=%.1fm slip@10=%.2f @20=%.2f",
           t95, revSpeed, 100.0f * revSpeed / def.topSpeed, brakeDist, radius[0], radius[1], slip[0], slip[1]);
}

// =============================== One kart ===============================
struct RampRun {
    float vEntry = 0, vMinRamp = 1e9f, vLip = 0, airTime = 0, jumpDist = 0, maxTiltAir = 0, finalTilt = 0;
    float maxPen = 0, vAfterLand = 0, worstTickDrop = 0;
    bool reachedLip = false, landed = false, finite = true;
};
RampRun runRamp(Impl impl, int r, float v0)
{
    using namespace layout;
    Harness h(impl);
    float ride = rideHeight(h.w.def);
    int k = spawnKart(h.w, Vec3(kRampX0 - 30.0f, ride, kRampZ[r]), kPi / 2, v0, v0 > 20.0f ? 600 : 0);
    h.setInput(k, 1, 0);
    RampRun rr;
    float lipX = kRampX0 + kRampLen;
    int lipTick = -1, landTick = -1;
    float prevV = v0;
    for (int t = 0; t < 420; ++t) {
        h.tick();
        const KartState& ks = h.kart(k);
        rr.finite = rr.finite && finiteKart(ks);
        float x = ks.pos[0], v = speed(ks);
        rr.maxPen = std::fmax(rr.maxPen, h.arena->chassisPenetration(Q(ks.rot), pos(ks)));
        if (x < kRampX0 - 1.0f) rr.vEntry = v;
        if (x >= kRampX0 - 1.0f && x <= lipX && lipTick < 0) {
            rr.vMinRamp = std::fmin(rr.vMinRamp, v);
            rr.worstTickDrop = std::fmax(rr.worstTickDrop, (prevV - v) / std::fmax(prevV, 1e-3f));
        }
        if (lipTick < 0 && x > lipX) { lipTick = t; rr.vLip = v; rr.reachedLip = true; }
        if (lipTick >= 0 && landTick < 0) {
            rr.maxTiltAir = std::fmax(rr.maxTiltAir, tiltDeg(ks));
            if (t > lipTick + 3 && (ks.flags & 0xFu)) { landTick = t; rr.landed = true; rr.airTime = (t - lipTick) / 60.0f; rr.jumpDist = x - lipX; }
        }
        if (landTick >= 0 && t == landTick + 60) rr.vAfterLand = v;
        prevV = v;
        if (landTick >= 0 && t > landTick + 90) { rr.finalTilt = tiltDeg(ks); break; }
    }
    return rr;
}

struct SeamRun { float minV = 1e9f, coastV = 0, landV = 0, maxPen = 0, worstTickDrop = 0; };
SeamRun runSeamLane(Impl impl, float laneZ)
{
    using namespace layout;
    SeamRun sr;
    float ride = rideHeight(defaultDef());
    { // full throttle at top speed across the strip
        Harness h(impl);
        int k = spawnKart(h.w, Vec3(-40, ride, laneZ), kPi / 2, 20.0f);
        h.setInput(k, 1, 0);
        float prev = 20.0f;
        for (int t = 0; t < 400 && h.kart(k).pos[0] < 78.0f; ++t) {
            h.tick();
            const KartState& ks = h.kart(k);
            float v = speed(ks);
            if (ks.pos[0] > 2.0f) {
                sr.minV = std::fmin(sr.minV, v);
                sr.worstTickDrop = std::fmax(sr.worstTickDrop, (prev - v) / prev);
            }
            prev = v;
            sr.maxPen = std::fmax(sr.maxPen, h.arena->chassisPenetration(Q(ks.rot), pos(ks)));
        }
    }
    { // coasting from 20 m/s: speed when crossing x = 35
        Harness h(impl);
        int k = spawnKart(h.w, Vec3(-2, ride, laneZ), kPi / 2, 20.0f);
        for (int t = 0; t < 600; ++t) { h.tick(); if (h.kart(k).pos[0] >= 35.0f) { sr.coastV = speed(h.kart(k)); break; } }
    }
    { // landing on the strip from 1.5 m at 20 m/s (chassis contact), coasting: speed at x = 50
        Harness h(impl);
        int k = spawnKart(h.w, Vec3(8, ride + 1.5f, laneZ), kPi / 2, 20.0f);
        for (int t = 0; t < 600; ++t) {
            h.tick();
            const KartState& ks = h.kart(k);
            sr.maxPen = std::fmax(sr.maxPen, h.arena->chassisPenetration(Q(ks.rot), pos(ks)));
            if (ks.pos[0] >= 50.0f) { sr.landV = speed(ks); break; }
        }
    }
    return sr;
}

struct BridgeRun { float minDeckClear = 1e9f, maxDeckRise = -1e9f, maxTilt = 0, maxUnderY = 0, maxPen = 0, dropMinClear = 1e9f; bool insideRails = true, finite = true; };
BridgeRun runBridge(Impl impl)
{
    using namespace layout;
    BridgeRun br;
    float ride = rideHeight(defaultDef());
    { // (a) on the deck at 25 m/s with a slalom that rubs both railings
        Harness h(impl);
        int k = spawnKart(h.w, Vec3(kBridgeX0 + 2.0f, kBridgeTop + ride, -40.0f), kPi / 2, 25.0f, 600);
        for (int t = 0; t < 300; ++t) {
            h.setInput(k, 1, 0.8f * std::sin(t * 2.0f * kPi / 60.0f * 0.7f));
            h.tick();
            const KartState& ks = h.kart(k);
            br.finite = br.finite && finiteKart(ks);
            if (ks.pos[0] > kBridgeX1 - 1.0f) break;
            br.minDeckClear = std::fmin(br.minDeckClear, ks.pos[1] - (kBridgeTop + ride));
            br.maxDeckRise = std::fmax(br.maxDeckRise, ks.pos[1] - (kBridgeTop + ride));
            br.maxTilt = std::fmax(br.maxTilt, tiltDeg(ks));
            br.insideRails = br.insideRails && ks.pos[2] > kBridgeZ0 && ks.pos[2] < kBridgeZ1;
            br.maxPen = std::fmax(br.maxPen, h.arena->chassisPenetration(Q(ks.rot), pos(ks)));
        }
    }
    { // (b) the road under the bridge at 25 m/s: must stay on the lower level
        Harness h(impl);
        int k = spawnKart(h.w, Vec3(kBridgeX0 - 15.0f, ride, -40.0f), kPi / 2, 25.0f, 600);
        h.setInput(k, 1, 0);
        for (int t = 0; t < 240 && h.kart(k).pos[0] < kBridgeX1 + 5.0f; ++t) {
            h.tick();
            br.maxUnderY = std::fmax(br.maxUnderY, h.kart(k).pos[1] - ride);
            br.maxPen = std::fmax(br.maxPen, h.arena->chassisPenetration(Q(h.kart(k).rot), pos(h.kart(k))));
        }
    }
    { // (c) dropping 4 m onto the deck at 25 m/s
        Harness h(impl);
        int k = spawnKart(h.w, Vec3(kBridgeX0 + 4.0f, kBridgeTop + ride + 4.0f, -40.0f), kPi / 2, 25.0f, 600);
        h.setInput(k, 1, 0);
        for (int t = 0; t < 240 && h.kart(k).pos[0] < kBridgeX1 - 1.0f; ++t) {
            h.tick();
            const KartState& ks = h.kart(k);
            br.dropMinClear = std::fmin(br.dropMinClear, ks.pos[1] - (kBridgeTop + ride));
            br.maxPen = std::fmax(br.maxPen, h.arena->chassisPenetration(Q(ks.rot), pos(ks)));
        }
    }
    return br;
}

struct DropResult { float bounce = 0, settle = 99, maxPen = 0; int touchdown = -1; bool chassisHit = false; };
DropResult runDrop(Impl impl, const HandlingDef& def, float height)
{
    Harness h(impl, def);
    float rest = rideHeight(h.w.def);
    int k = spawnKart(h.w, Vec3(layout::kOpenX, rest + height, -40.0f), 0.0f, 0.0f);
    const int N = 240;
    float ys[N], vys[N];
    DropResult r;
    for (int t = 0; t < N; ++t) {
        h.tick();
        const KartState& ks = h.kart(k);
        ys[t] = ks.pos[1];
        vys[t] = ks.vel[1];
        if (r.touchdown < 0 && (ks.flags & 0xFu)) r.touchdown = t;
        if (ks.flags & kChassisGround) r.chassisHit = true;
        r.maxPen = std::fmax(r.maxPen, h.arena->chassisPenetration(Q(ks.rot), pos(ks)));
    }
    float restY = ys[N - 1];
    if (r.touchdown < 0) return r;
    int firstUp = N;
    for (int t = r.touchdown; t < N; ++t) if (vys[t] >= 0.0f) { firstUp = t; break; }
    for (int t = firstUp; t < N; ++t) r.bounce = std::fmax(r.bounce, ys[t] - restY);
    int settled = N;
    for (int t = N - 1; t >= r.touchdown; --t) {
        if (std::fabs(ys[t] - restY) < 0.02f && std::fabs(vys[t]) < 0.1f) settled = t; else break;
    }
    r.settle = (float)(settled - r.touchdown) / 60.0f;
    return r;
}

struct WallRun { float maxPen = 0, vtIn = 0, vtOut = 0, minVt = 1e9f, worstTickDrop = 0, maxRise = 0, maxTilt = 0; bool tunnelled = false, touched = false; };
WallRun runWall(Impl impl, float faceZ, float speedIn, float angleDeg)
{
    Harness h(impl);
    float ride = rideHeight(h.w.def);
    float a = angleDeg * kPi / 180.0f;
    Vec3 dir(std::cos(a), 0, -std::sin(a));
    int k = spawnKart(h.w, Vec3(0.0f, ride, faceZ + 6.0f), yawOf(dir), speedIn, speedIn > 20.0f ? 600 : 0);
    h.setInput(k, 1, 0);
    WallRun wr;
    int contact = -1;
    float prev = 0;
    for (int t = 0; t < 180; ++t) {
        h.tick();
        const KartState& ks = h.kart(k);
        wr.maxPen = std::fmax(wr.maxPen, h.arena->chassisPenetration(Q(ks.rot), pos(ks)));
        if (ks.pos[2] < faceZ) wr.tunnelled = true;
        wr.maxRise = std::fmax(wr.maxRise, ks.pos[1] - ride);
        wr.maxTilt = std::fmax(wr.maxTilt, tiltDeg(ks));
        float vt = ks.vel[0];
        if (contact < 0 && (ks.flags & kWallContact)) { contact = t; wr.vtIn = prev > 0 ? prev : vt; wr.touched = true; }
        if (contact >= 0 && t <= contact + 30) {
            wr.minVt = std::fmin(wr.minVt, vt);
            wr.worstTickDrop = std::fmax(wr.worstTickDrop, (prev - vt) / std::fmax(prev, 1e-3f));
        }
        if (contact >= 0 && t == contact + 30) wr.vtOut = vt;
        prev = vt;
    }
    return wr;
}

// =============================== Several karts ===============================
struct TwoKartRun {
    float pushDist = 0, targetMaxSpeed = 0, maxPenTarget = 0, maxPenPusher = 0, maxPairPen = 0, minFaceDist = 1e9f;
    float maxRise = 0, maxTilt = 0;
    bool pushedOff = false, tunnelled = false, flipped = false;
    KartState finalK[2];
    uint8_t cooldown = 0;
};

// Ledge push: target parked 1.5 m from the 1 m ledge edge, side-on; pusher hits its side at `v`.
TwoKartRun runLedgePush(Impl impl, float v, bool swapIds)
{
    using namespace layout;
    Harness h(impl);
    float ride = rideHeight(h.w.def);
    int T = swapIds ? 1 : 0, P = swapIds ? 0 : 1;
    Vec3 tPos(40.0f, kLedgeTop + ride, kLedgeZ1 - 1.5f), pPos(40.0f, kLedgeTop + ride, kLedgeZ1 - 1.5f - 6.0f);
    h.w.s.numKarts = 2;
    placeKart(h.w, T, tPos, kPi / 2, 0.0f, 0);
    placeKart(h.w, P, pPos, 0.0f, v, 0);
    TwoKartRun r;
    int contact = -1;
    for (int t = 0; t < 240; ++t) {
        h.setInput(T, 0, 0);
        h.setInput(P, contact >= 0 ? -1.0f : 1.0f, 0); // ram, then brake
        h.tick();
        if (contact < 0 && (h.kart(T).flags & kBumped)) contact = t;
        r.targetMaxSpeed = std::fmax(r.targetMaxSpeed, planarSpeed(h.kart(T)));
        r.flipped = r.flipped || tiltDeg(h.kart(T)) > 90.0f;
    }
    r.pushDist = std::sqrt((h.kart(T).pos[0] - tPos.GetX()) * (h.kart(T).pos[0] - tPos.GetX()) +
                           (h.kart(T).pos[2] - tPos.GetZ()) * (h.kart(T).pos[2] - tPos.GetZ()));
    r.pushedOff = h.kart(T).pos[1] < kLedgeTop * 0.5f + ride && h.kart(T).pos[2] > kLedgeZ1;
    r.finalK[0] = h.kart(T);
    r.finalK[1] = h.kart(P);
    r.cooldown = h.w.s.pairCooldown[0][1];
    return r;
}

// Wall pin: target parked against a wall/railing, pusher drives into its side at top speed and keeps pushing.
TwoKartRun runWallPin(Impl impl, bool railing, bool swapIds)
{
    using namespace layout;
    Harness h(impl);
    float ride = rideHeight(h.w.def);
    float faceZ = railing ? kBridgeZ0 + kRailThick : kWallFaceZ;
    float y = (railing ? kBridgeTop : 0.0f) + ride;
    int T = swapIds ? 1 : 0, P = swapIds ? 0 : 1;
    Vec3 tPos(60.0f, y, faceZ + h.w.def.chassisRadius + 0.1f), pPos(60.0f, y, faceZ + h.w.def.chassisRadius + 0.1f + 3.4f);
    h.w.s.numKarts = 2;
    placeKart(h.w, T, tPos, kPi / 2, 0.0f, 0);
    placeKart(h.w, P, pPos, kPi, 20.0f, 0);
    TwoKartRun r;
    for (int t = 0; t < 120; ++t) {
        h.setInput(T, 0, 0);
        h.setInput(P, 1, 0);
        h.tick();
        r.maxPenTarget = std::fmax(r.maxPenTarget, h.arena->chassisPenetration(Q(h.kart(T).rot), pos(h.kart(T))));
        r.maxPenPusher = std::fmax(r.maxPenPusher, h.arena->chassisPenetration(Q(h.kart(P).rot), pos(h.kart(P))));
        r.maxPairPen = std::fmax(r.maxPairPen, h.w.diag.maxPairPenAfter);
        r.minFaceDist = std::fmin(r.minFaceDist, h.kart(T).pos[2] - faceZ);
        if (h.kart(T).pos[2] < faceZ || h.kart(P).pos[2] < faceZ) r.tunnelled = true;
        for (int s2 : {T, P}) {
            r.maxRise = std::fmax(r.maxRise, h.kart(s2).pos[1] - y);
            r.maxTilt = std::fmax(r.maxTilt, tiltDeg(h.kart(s2)));
        }
    }
    r.finalK[0] = h.kart(T);
    r.finalK[1] = h.kart(P);
    r.cooldown = h.w.s.pairCooldown[0][1];
    return r;
}

struct HeadOnRun { bool tunnelled = false; float maxPairPen = 0, maxSpeedAfter = 0; int contactTick = -1; int64_t ccdFixes = 0; };
HeadOnRun runHeadOn(Impl impl, float vEach, float offset)
{
    Harness h(impl);
    float ride = rideHeight(h.w.def);
    int boost = vEach > 20.0f ? 600 : 0;
    int a = spawnKart(h.w, Vec3(layout::kOpenX - 15.0f, ride, 100.0f + 0.5f * offset), kPi / 2, vEach, boost);
    int b = spawnKart(h.w, Vec3(layout::kOpenX + 15.0f, ride, 100.0f - 0.5f * offset), -kPi / 2, vEach, boost);
    h.setInput(a, 1, 0);
    h.setInput(b, 1, 0);
    HeadOnRun r;
    for (int t = 0; t < 120; ++t) {
        h.tick();
        float dx = h.kart(b).pos[0] - h.kart(a).pos[0];
        float dz = std::fabs(h.kart(b).pos[2] - h.kart(a).pos[2]);
        if (dx < 0.0f && dz < 2.0f * h.w.def.chassisRadius) r.tunnelled = true;
        r.maxPairPen = std::fmax(r.maxPairPen, h.w.diag.maxPairPenAfter);
        if (r.contactTick < 0 && h.w.diag.kartContacts > 0) r.contactTick = t;
        if (r.contactTick >= 0) r.maxSpeedAfter = std::fmax(r.maxSpeedAfter, std::fmax(speed(h.kart(a)), speed(h.kart(b))));
    }
    r.ccdFixes = h.w.diag.tunnelFixes;
    return r;
}

struct PileRun {
    int firstContact = -1;
    float resolveTime = 99, maxSpeedAfter = 0, maxPlanarAfter = 0, maxPenEnd = 0, maxRise = 0;
    KartState finalK[kMaxKarts];
    uint8_t cooldown[kMaxKarts][kMaxKarts];
};
// 8 karts on a 12 m circle driving inwards at top speed. perm maps slot -> kart identity.
PileRun runPileUp(Impl impl, bool hold, const int* perm)
{
    Harness h(impl);
    float ride = rideHeight(h.w.def);
    const int N = 8;
    h.w.s.numKarts = N;
    for (int slot = 0; slot < N; ++slot) {
        int id = perm ? perm[slot] : slot;
        float ang = (float)id * (2.0f * kPi / N) + 0.12f * (float)(id % 3);
        Vec3 p(layout::kOpenX + 12.0f * std::sin(ang), ride, 12.0f * std::cos(ang));
        placeKart(h.w, slot, p, ang + kPi, 20.0f, 0);
    }
    PileRun r;
    const int T = 180;
    float pen[T];
    for (int t = 0; t < T; ++t) {
        for (int s = 0; s < N; ++s) h.setInput(s, (hold || r.firstContact < 0) ? 1.0f : 0.0f, 0);
        h.tick();
        pen[t] = h.w.diag.maxPairPenAfter;
        if (r.firstContact < 0 && h.w.diag.kartContacts > 0) r.firstContact = t;
        if (r.firstContact >= 0)
            for (int s = 0; s < N; ++s) {
                r.maxSpeedAfter = std::fmax(r.maxSpeedAfter, speed(h.kart(s)));
                r.maxPlanarAfter = std::fmax(r.maxPlanarAfter, planarSpeed(h.kart(s)));
                r.maxRise = std::fmax(r.maxRise, h.kart(s).pos[1] - ride);
            }
    }
    if (r.firstContact >= 0) {
        int resolved = T;
        for (int t = T - 1; t >= r.firstContact; --t) { if (pen[t] < 0.02f) resolved = t; else break; }
        r.resolveTime = (resolved - r.firstContact) / 60.0f;
    }
    r.maxPenEnd = pen[T - 1];
    for (int s = 0; s < N; ++s) r.finalK[s] = h.kart(s);
    std::memcpy(r.cooldown, h.w.s.pairCooldown, sizeof(r.cooldown));
    return r;
}

// =============================== Determinism / rollback ===============================
// Records inputs and per-tick hashes for a server run of the mixed scenario.
struct Recording {
    std::vector<std::array<InputCmd, kMaxKarts>> inputs;
    std::vector<uint64_t> hState, hFull;
    Diag diag;
    int32_t entityHits = 0;
};
void recordMixed(Impl impl, int ticks, ArenaOptions opt, bool canonicalise, Recording& rec, int numEntities = 20)
{
    Harness h(impl, defaultDef(), opt);
    h.w.canonicaliseHidden = canonicalise;
    setupMixed(h, numEntities);
    Mixed m;
    initMixedGen(m);
    rec.inputs.clear(); rec.hState.clear(); rec.hFull.clear();
    for (int t = 0; t < ticks; ++t) {
        std::array<InputCmd, kMaxKarts> in{};
        mixedInputs(h, m, in.data());
        rec.inputs.push_back(in);
        std::memcpy(h.in, in.data(), sizeof(h.in));
        h.tick();
        rec.hState.push_back(hashState(h.w));
        rec.hFull.push_back(hashFull(h.w));
    }
    rec.diag = h.w.diag;
    rec.entityHits = h.w.s.entityHits;
}


// Positive control for the rollback tests: B plus a hidden per-kart memory that is NOT in the snapshot.
class MutantHiddenSweep final : public ArenaSweep {
public:
    explicit MutantHiddenSweep(std::unique_ptr<ArenaSweep> inner) : mInner(std::move(inner)) {}
    const char* name() const override { return "mutant"; }
    bool hasHiddenState() const override { return false; } // lies, on purpose
    size_t saveKart(int, uint8_t*, size_t) const override { return 0; }
    void restoreKart(int, const uint8_t*, size_t) override {}
    void canonicalise(int, Vec3, Quat) override {}
    void resetKart(int slot, Vec3, Quat) override { mLast[slot] = Vec3::sZero(); }
    void sweep(int slot, Vec3 pos, Quat rot, Vec3 disp, SweepOut& out) override
    {
        mInner->sweep(slot, pos, rot, disp, out);
        out.pos += mLast[slot] * 2.0e-3f;          // depends on the previous tick: hidden history
        mLast[slot] = disp.NormalizedOr(Vec3::sZero());
    }
private:
    std::unique_ptr<ArenaSweep> mInner;
    Vec3 mLast[kMaxKarts] = {};
};
void makeMutant(Harness& h)
{
    h.sweep = std::make_unique<MutantHiddenSweep>(makeSweepOwn(*h.arena, h.w.def));
    h.w.sweep = h.sweep.get();
}

// Dense bumpy patch split over 4 bodies: chassis lands on the shared corner (>256 contacts for CV).
struct DenseRun { std::vector<uint64_t> hashes; int64_t cvMaxHits = 0, cvDup = 0, overflow = 0; uint64_t rawOrder = 0; float maxPen = 0; int maxActive = 0; };
DenseRun runDense(Impl impl, bool perturb, int cvMaxHits)
{
    ArenaOptions opt;
    opt.perturbBroadPhase = perturb;
    HandlingDef def = defaultDef();
    def.cvMaxHits = cvMaxHits;
    Harness h(impl, def, opt, false);
    float ride = rideHeight(h.w.def);
    using namespace layout;
    float cx = kDenseX0 + 0.5f * kDenseSize, cz = kDenseZ0 + 0.5f * kDenseSize;
    int k0 = spawnKart(h.w, Vec3(cx - 0.6f, ride + 3.0f, cz + 0.05f), kPi / 2, 2.0f);
    int k1 = spawnKart(h.w, Vec3(cx + 0.3f, ride + 4.0f, cz - 1.2f), 0.3f, 1.0f);
    QueryStats before = queryStats();
    DenseRun r;
    for (int t = 0; t < 150; ++t) {
        h.setInput(k0, t < 60 ? 0.0f : 0.6f, 0.0f);
        h.setInput(k1, t < 60 ? 0.0f : 0.5f, 0.4f);
        h.tick();
        r.hashes.push_back(hashFull(h.w));
        for (int k : {k0, k1}) r.maxPen = std::fmax(r.maxPen, h.arena->chassisPenetration(Q(h.kart(k).rot), pos(h.kart(k))));
    }
    r.cvMaxHits = h.w.diag.cvMaxHitsExceeded;
    r.maxActive = h.w.diag.maxActiveContacts;
    r.cvDup = h.w.diag.cvDupKeys;
    r.overflow = h.w.diag.hitOverflow;
    r.rawOrder = queryStats().rawOrderHash ^ before.rawOrderHash;
    return r;
}

void denseContacts(Impl impl, int cvMaxHits)
{
    DenseRun a = runDense(impl, false, cvMaxHits), b = runDense(impl, true, cvMaxHits);
    int firstDiff = -1;
    for (size_t t = 0; t < a.hashes.size(); ++t) if (a.hashes[t] != b.hashes[t]) { firstDiff = (int)t; break; }
    char nm[64];
    std::snprintf(nm, sizeof(nm), "dense patch, perturbed BP%s", cvMaxHits != 256 ? " (CV cap 64)" : "");
    report(firstDiff < 0, "determinism", nm, impl,
           "first differing tick=%d | max chassis contacts in one sweep=%d | CV maxHitsExceeded ticks=%lld dupKeys=%lld | own-collector overflow=%lld | raw arrival order differs=%d | pen=%.3fm",
           firstDiff, a.maxActive, (long long)a.cvMaxHits, (long long)a.cvDup, (long long)a.overflow, a.rawOrder != b.rawOrder, a.maxPen);
}

// CharacterVirtual blob layout (Jolt 5.6.0 SaveState): 93-byte fixed prefix (ground state, pos, rot,
// vel, dt, maxHitsExceeded), uint32 contact count, then 73 bytes per contact with mHadCollision.
constexpr size_t kCvPrefix = 93, kCvContact = 73;
int cvContactCount(const uint8_t* blob, size_t n)
{
    if (n < kCvPrefix + 4 || (n - kCvPrefix - 4) % kCvContact != 0) return -1;
    uint32_t stored;
    std::memcpy(&stored, blob + kCvPrefix, 4);
    S1_CHECK(stored == (n - kCvPrefix - 4) / kCvContact, "unexpected CharacterVirtual blob layout");
    return (int)stored;
}
bool cvContactsDiffer(const uint8_t* a, size_t na, const uint8_t* b, size_t nb)
{
    if (na != nb) return true;
    return na > kCvPrefix && std::memcmp(a + kCvPrefix, b + kCvPrefix, na - kCvPrefix) != 0;
}

// Targeted R2: server snapshots while the pinned kart is pressed into the railing (holds contacts);
// the client mispredicted the pusher (it braked 30 ticks earlier), so its hidden contacts differ.
void rollbackPin(Impl impl)
{
    using namespace layout;
    const int N = 19;
    int mismatches = 0, mismatchesFull = 0, checked = 0, srvKartsWithContacts = 0, contactsDiffer = 0, snaps = 0;
    for (int S : {24, 36, 48, 60, 72}) {
        auto setup = [&](Harness& h) {
            float ride = rideHeight(h.w.def), faceZ = kBridgeZ0 + kRailThick, y = kBridgeTop + ride;
            h.w.s.numKarts = 2;
            placeKart(h.w, 0, Vec3(60.0f, y, faceZ + h.w.def.chassisRadius + 0.1f), kPi / 2, 0.0f, 0);
            placeKart(h.w, 1, Vec3(60.0f, y, faceZ + h.w.def.chassisRadius + 3.5f), kPi, 20.0f, 0);
        };
        auto inputs = [&](Harness& h, int t, bool mispredict) {
            h.setInput(0, 0, 0);
            h.setInput(1, (mispredict && t >= S - 30) ? -1.0f : 1.0f, 0);
        };
        Harness srv(impl), cli(impl);
        setup(srv);
        setup(cli);
        for (int t = 0; t < S; ++t) { inputs(srv, t, false); srv.tick(); inputs(cli, t, true); cli.tick(); }
        Snapshot snap;
        takeSnapshot(srv.w, snap);
        for (int k = 0; k < 2; ++k) {
            uint8_t cb[kHiddenBlobCap];
            size_t cn = cli.sweep->saveKart(k, cb, sizeof(cb));
            if (impl == Impl::A_CV && cvContactCount(snap.blob[k], snap.blobN[k]) > 0) ++srvKartsWithContacts;
            if (impl == Impl::A_CV && cvContactsDiffer(snap.blob[k], snap.blobN[k], cb, cn)) ++contactsDiffer;
        }
        ++snaps;
        std::vector<uint64_t> sh, sf;
        for (int t = S; t < S + N; ++t) { inputs(srv, t, false); srv.tick(); sh.push_back(hashState(srv.w)); sf.push_back(hashFull(srv.w)); }
        restoreSnapshot(cli.w, snap, false); // client keeps its OWN hidden state
        for (int t = S; t < S + N; ++t) {
            inputs(cli, t, false);
            cli.tick();
            ++checked;
            if (hashState(cli.w) != sh[t - S]) ++mismatches;
            if (hashFull(cli.w) != sf[t - S]) ++mismatchesFull;
        }
    }
    report(mismatches == 0, "rollback", "R2 targeted: pinned vs railing", impl,
           "N=%d x %d snapshots: state mismatches=%d/%d full(incl. hidden)=%d | server kart-snapshots holding CV contacts=%d/%d, client CV contact list differed=%d/%d",
           N, snaps, mismatches, checked, mismatchesFull, srvKartsWithContacts, 2 * snaps, contactsDiffer, 2 * snaps);
}

// Concave inside corner (long wall + end wall): drive in at 30 deg, then reverse out.
void insideCorner(Impl impl)
{
    using namespace layout;
    Harness h(impl);
    float ride = rideHeight(h.w.def), a = 30.0f * kPi / 180.0f;
    Vec3 dir(std::cos(a), 0, -std::sin(a));
    int k = spawnKart(h.w, Vec3(kCornerX - 14.0f, ride, kWallFaceZ + 6.0f), yawOf(dir), 20.0f);
    float maxPen = 0, maxRise = 0;
    bool through = false;
    Vec3 atStop;
    for (int t = 0; t < 240; ++t) {
        h.setInput(k, t < 120 ? 1.0f : -1.0f, 0.0f);
        h.tick();
        const KartState& ks = h.kart(k);
        maxPen = std::fmax(maxPen, h.arena->chassisPenetration(Q(ks.rot), pos(ks)));
        maxRise = std::fmax(maxRise, ks.pos[1] - ride);
        if (ks.pos[0] > kCornerX || ks.pos[2] < kWallFaceZ) through = true;
        if (t == 119) atStop = pos(ks);
    }
    float backedOut = (pos(h.kart(k)) - atStop).Length();
    report(maxPen < 0.02f && !through && backedOut > 3.0f && maxRise < 0.3f, "one-kart", "inside corner: drive in @20, reverse out", impl,
           "pen=%.4fm through=%d backed out %.2fm in 2s (needs >3) maxRise=%.2fm corner gap at stop: x=%.2f z=%.2f",
           maxPen, through, backedOut, maxRise, kCornerX - atStop.GetX(), atStop.GetZ() - kWallFaceZ);
}

void determinism(Impl impl)
{
    Recording r1, r2, r3;
    QueryStats q0 = queryStats();
    recordMixed(impl, 600, ArenaOptions{}, false, r1);
    QueryStats q1 = queryStats();
    recordMixed(impl, 600, ArenaOptions{}, false, r2);
    int firstDiff = -1;
    for (size_t t = 0; t < r1.hFull.size(); ++t) if (r1.hFull[t] != r2.hFull[t]) { firstDiff = (int)t; break; }
    char nm[64];
    std::snprintf(nm, sizeof(nm), "same inputs twice (%s)", siteName());
    report(firstDiff < 0, "determinism", nm, impl,
           "600 ticks, 8 karts+20 entities, first differing tick=%d, final hash=%016llx", firstDiff,
           (unsigned long long)r1.hFull.back());
    info("determinism", "diagnostics of that run", impl,
         "kart contacts=%lld bumps=%lld entity hits=%d CV dupKeys=%lld CV maxHitsExceeded=%lld max chassis contacts=%d own-collector overflow=%lld",
         (long long)r1.diag.kartContacts, (long long)r1.diag.bumps, r1.entityHits, (long long)r1.diag.cvDupKeys,
         (long long)r1.diag.cvMaxHitsExceeded, r1.diag.maxActiveContacts, (long long)r1.diag.hitOverflow);
    // Broadphase perturbation: same bodies/IDs, different tree (decoys added+removed, not optimised).
    ArenaOptions pert;
    pert.perturbBroadPhase = true;
    QueryStats q2 = queryStats();
    recordMixed(impl, 600, pert, false, r3);
    QueryStats q3 = queryStats();
    firstDiff = -1;
    for (size_t t = 0; t < r1.hFull.size(); ++t) if (r1.hFull[t] != r3.hFull[t]) { firstDiff = (int)t; break; }
    uint64_t rawA = q1.rawOrderHash ^ q0.rawOrderHash, rawB = q3.rawOrderHash ^ q2.rawOrderHash;
    std::snprintf(nm, sizeof(nm), "perturbed broadphase (%s)", siteName());
    report(firstDiff < 0, "determinism", nm, impl,
           "first differing tick=%d | own-query raw arrival order differs=%d (out-of-order arrivals %llu vs %llu of %llu hits)",
           firstDiff, rawA != rawB, (unsigned long long)(q1.outOfOrder - q0.outOfOrder),
           (unsigned long long)(q3.outOfOrder - q2.outOfOrder), (unsigned long long)(q1.hits - q0.hits));
}

// Rollback equivalence with quantisation (ADR-004). Several variants; see report text.
void rollback(Impl impl, bool mutant)
{
    const int ticks = 480, N = 19;
    const int snaps[] = {60, 120, 180, 240, 300, 360, 420};
    for (int variant = 0; variant < 4; ++variant) {
        bool canonical = variant == 3;
        if (canonical && (impl == Impl::B_Own || mutant)) continue;
        if (mutant && variant == 1) continue;
        Recording rec;
        recordMixed(impl, ticks, ArenaOptions{}, canonical, rec);
        int mismatches = 0, mismatchesFull = 0, checked = 0, divergedState = 0, srvKartContacts = 0, contactDiverged = 0;
        double maxPosErr = 0;
        for (int S : snaps) {
            // Server: rerun to S, take snapshot (quantises live state), continue N ticks.
            Harness srv(impl);
            if (mutant) makeMutant(srv);
            srv.w.canonicaliseHidden = canonical;
            setupMixed(srv, 20);
            for (int t = 0; t < S; ++t) { std::memcpy(srv.in, rec.inputs[t].data(), sizeof(srv.in)); srv.tick(); }
            Snapshot snap;
            takeSnapshot(srv.w, snap);
            std::vector<uint64_t> sh, sf;
            std::vector<KartState> sk;
            for (int t = S; t < S + N; ++t) {
                std::memcpy(srv.in, rec.inputs[t].data(), sizeof(srv.in));
                srv.tick();
                sh.push_back(hashState(srv.w)); sf.push_back(hashFull(srv.w));
                sk.push_back(srv.kart(3));
            }
            if (variant == 0) {
                // R0 (ADR-003 literal): same world: restore S (+hidden state), step N again.
                restoreSnapshot(srv.w, snap, true);
                for (int t = S; t < S + N; ++t) {
                    std::memcpy(srv.in, rec.inputs[t].data(), sizeof(srv.in));
                    srv.tick();
                    ++checked;
                    if (hashState(srv.w) != sh[t - S]) ++mismatches;
                    if (hashFull(srv.w) != sf[t - S]) ++mismatchesFull;
                }
                continue;
            }
            // Client: a separate world. variant 1 = same input history; 2/3 = mispredicted history
            // (karts 2,3,5 inputs held at their tick S-13 levels for the 12 ticks before S).
            Harness cli(impl);
            if (mutant) makeMutant(cli);
            cli.w.canonicaliseHidden = canonical;
            setupMixed(cli, 20);
            for (int t = 0; t < S; ++t) {
                std::array<InputCmd, kMaxKarts> in = rec.inputs[t];
                if (variant >= 2 && t >= S - 12)
                    for (int k : {2, 3, 5}) { in[k] = rec.inputs[S - 13][k]; in[k].steer = (int8_t)-in[k].steer; }
                std::memcpy(cli.in, in.data(), sizeof(cli.in));
                cli.tick();
            }
            // Restore the server's quantised snapshot; hidden state stays the client's own (it never
            // travels in a snapshot) - except variant 1, where it equals the server's anyway.
            { // non-vacuity: did the client's history really differ before the restore?
                uint8_t q[kQuantCap];
                size_t qn = quantiseWorld(cli.w.s, q, sizeof(q));
                if (qn != snap.qn || std::memcmp(q, snap.q, qn) != 0) ++divergedState;
                if (impl == Impl::A_CV)
                    for (int k = 0; k < cli.w.s.numKarts; ++k) {
                        uint8_t cb[kHiddenBlobCap];
                        size_t cn = cli.sweep->saveKart(k, cb, sizeof(cb));
                        if (cvContactCount(snap.blob[k], snap.blobN[k]) > 0) ++srvKartContacts;
                        if (cvContactsDiffer(snap.blob[k], snap.blobN[k], cb, cn)) ++contactDiverged;
                    }
            }
            restoreSnapshot(cli.w, snap, false);
            for (int t = S; t < S + N; ++t) {
                std::memcpy(cli.in, rec.inputs[t].data(), sizeof(cli.in));
                cli.tick();
                ++checked;
                if (hashState(cli.w) != sh[t - S]) {
                    ++mismatches;
                    maxPosErr = std::fmax(maxPosErr, (pos(cli.kart(3)) - pos(sk[t - S])).Length());
                }
                if (hashFull(cli.w) != sf[t - S]) ++mismatchesFull;
            }
        }
        const char* names[4] = {"R0 save/step/restore/step", "R1 client, same history", "R2 client, mispredicted history",
                                "R3 R2 + canonicalised hidden"};
        char nm[80];
        std::snprintf(nm, sizeof(nm), "%s%s (%s)", mutant ? "CONTROL mutant: " : "", names[variant], siteName());
        bool expectPass = !mutant; // the mutant hides history from the snapshot: every variant must catch it
        bool ok = (mismatches == 0) == expectPass;
        report(ok, "rollback", nm, impl,
               "N=%d x %d snapshots: state-hash mismatches=%d/%d, full-hash(incl. hidden) mismatches=%d | client diverged before restore: state %d/7; CV contact lists: server kart-snapshots with contacts %d/56, client contact list differed %d/56%s",
               N, (int)(sizeof(snaps) / sizeof(snaps[0])), mismatches, checked, mismatchesFull, divergedState,
               srvKartContacts, contactDiverged, mutant ? " (control: MUST mismatch)" : "");
    }
}

} // namespace

int main(int argc, char** argv)
{
    pinFloatingPoint();
    const char* only = "";
    const char* implFilter = "AB";
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--cv-predictive") && i + 1 < argc) defaultDef().cvPredictive = (float)std::atof(argv[++i]);
        else if (!std::strcmp(argv[i], "--cv-padding") && i + 1 < argc) defaultDef().cvPadding = (float)std::atof(argv[++i]);
        else if (!std::strcmp(argv[i], "--impl") && i + 1 < argc) implFilter = argv[++i];
        else only = argv[i];
    }
    std::printf("CONFIG cvPredictive=%.3f cvPadding=%.3f\n", defaultDef().cvPredictive, defaultDef().cvPadding);
    auto want = [&](const char* group) { return only[0] == 0 || std::strcmp(only, group) == 0; };
    std::vector<Impl> impls;
    if (std::strchr(implFilter, 'A')) impls.push_back(Impl::A_CV);
    if (std::strchr(implFilter, 'B')) impls.push_back(Impl::B_Own);
    using namespace layout;

    if (want("handling"))
        for (Impl impl : impls) handling(impl);

    if (want("ramps"))
        for (Impl impl : impls)
            for (int r = 0; r < 3; ++r) {
                RampRun rr = runRamp(impl, r, 20.0f);
                char name[64];
                std::snprintf(name, sizeof(name), "ramp %.0f deg + lip @20", kRampDeg[r]);
                bool pass = rr.finite && rr.reachedLip && rr.landed && rr.finalTilt < 10.0f && rr.maxPen < 0.02f &&
                            rr.vAfterLand > 10.0f && rr.worstTickDrop < 0.25f;
                report(pass, "one-kart", name, impl,
                       "entry=%.1f minOnRamp=%.1f lip=%.1f worstTickDrop=%.0f%% air=%.2fs jump=%.1fm maxTiltAir=%.0f finalTilt=%.1f vAfter=%.1f pen=%.3fm",
                       rr.vEntry, rr.vMinRamp, rr.vLip, 100 * rr.worstTickDrop, rr.airTime, rr.jumpDist, rr.maxTiltAir,
                       rr.finalTilt, rr.vAfterLand, rr.maxPen);
            }

    if (want("seams"))
        for (Impl impl : impls) {
            SeamRun ctl = runSeamLane(impl, kControlZ);
            info("one-kart", "seams control lane (coarse floor)", impl, "minV=%.2f coastV@35m=%.2f landV@50m=%.2f pen=%.3f",
                 ctl.minV, ctl.coastV, ctl.landV, ctl.maxPen);
            const float lanes[3] = {0.5f * (kSeamZ0 + kSeamZ1), 0.5f * (kSliverZ0 + kSliverZ1), 0.5f * (kTileZ0 + kTileZ1)};
            const char* names[3] = {"seams 0.25m tris @20 <5% loss", "seams sliver tris @20 <5% loss", "seams box tiles @20 <5% loss"};
            for (int l = 0; l < 3; ++l) {
                SeamRun s = runSeamLane(impl, lanes[l]);
                float lossThr = (ctl.minV - s.minV) / ctl.minV, lossCoast = (ctl.coastV - s.coastV) / ctl.coastV;
                float lossLand = (ctl.landV - s.landV) / ctl.landV;
                float worst = std::fmax(lossThr, std::fmax(lossCoast, lossLand));
                report(worst < 0.05f && s.maxPen < 0.02f, "one-kart", names[l], impl,
                       "loss vs control: throttle-min=%.2f%% coast=%.2f%% landing=%.2f%% worstTickDrop=%.2f%% pen=%.3fm",
                       100 * lossThr, 100 * lossCoast, 100 * lossLand, 100 * s.worstTickDrop, s.maxPen);
            }
        }

    if (want("bridge"))
        for (Impl impl : impls) {
            BridgeRun b = runBridge(impl);
            bool pass = b.finite && b.minDeckClear > -0.25f && b.insideRails && b.maxUnderY < 0.3f && b.dropMinClear > -0.25f &&
                        b.maxPen < 0.02f && b.maxDeckRise < 0.3f && b.maxTilt < 30.0f;
            report(pass, "one-kart", "bridge 3m up @25, no fall-through", impl,
                   "deck slalom vs rails: clearance min=%.3f max=%.3fm maxTilt=%.0fdeg insideRails=%d | under-bridge max rise=%.3fm | 4m drop onto deck min clearance=%.3fm | pen=%.3fm",
                   b.minDeckClear, b.maxDeckRise, b.maxTilt, b.insideRails, b.maxUnderY, b.dropMinClear, b.maxPen);
        }

    if (want("drop"))
        for (Impl impl : impls) {
            DropResult d = runDrop(impl, defaultDef(), 3.0f);
            report(d.settle <= 0.5f && d.bounce < 0.2f && d.maxPen < 0.02f, "one-kart", "3m drop settles <0.5s, bounce<0.2m",
                   impl, "settle=%.3fs bounce=%.3fm chassisBottomed=%d pen=%.4fm", d.settle, d.bounce, d.chassisHit, d.maxPen);
            HandlingDef raw = defaultDef();
            raw.landingAssistTicks = 0;
            DropResult d2 = runDrop(impl, raw, 3.0f);
            info("one-kart", "3m drop WITHOUT landing assist", impl, "settle=%.3fs bounce=%.3fm", d2.settle, d2.bounce);
        }

    if (want("walls"))
        for (Impl impl : impls) {
            const float faces[3] = {kWallFaceZ, kSegWallFaceZ, kMeshWallFaceZ};
            const char* names[3] = {"wall run 30deg @25 (single box)", "wall run 30deg @25 (2m segments)", "wall run 30deg @25 (tri mesh)"};
            float refMin = 0;
            for (int wi = 0; wi < 3; ++wi) {
                WallRun w = runWall(impl, faces[wi], 25.0f, 30.0f);
                if (wi == 0) refMin = w.minVt;
                else {
                    float snag = (refMin - w.minVt) / refMin;
                    report(snag < 0.05f, "one-kart", wi == 1 ? "wall seams snag (segments) <5%" : "wall seams snag (tri mesh) <5%", impl,
                           "min tangential speed %.2f vs %.2f on the seamless box wall: extra loss %.1f%%", w.minVt, refMin, 100 * snag);
                }
                bool slides = w.touched && w.minVt > 0.6f * w.vtIn;
                report(slides && w.maxPen < 0.02f && !w.tunnelled && w.maxRise < 0.3f && w.maxTilt < 30.0f, "one-kart", names[wi], impl,
                       "pen=%.4fm tunnelled=%d vTangIn=%.1f min=%.1f after0.5s=%.1f worstTickDrop=%.1f%% maxRise=%.2fm maxTilt=%.0f", w.maxPen, w.tunnelled,
                       w.vtIn, w.minVt, w.vtOut, 100 * w.worstTickDrop, w.maxRise, w.maxTilt);
            }
        }

    if (want("push"))
        for (Impl impl : impls)
            for (float v : {10.0f, 20.0f}) {
                TwoKartRun r = runLedgePush(impl, v, false);
                char name[64];
                std::snprintf(name, sizeof(name), "side push off 1m ledge @%.0f", v);
                report(r.pushedOff && !r.flipped, "multi-kart", name, impl,
                       "pushed off=%d push distance=%.2fm target peak speed=%.1fm/s flipped=%d", r.pushedOff, r.pushDist,
                       r.targetMaxSpeed, r.flipped);
            }

    if (want("pin"))
        for (Impl impl : impls)
            for (bool railing : {true, false}) {
                TwoKartRun r = runWallPin(impl, railing, false);
                report(r.maxPenTarget < 0.02f && r.maxPenPusher < 0.02f && !r.tunnelled && r.maxRise < 0.3f && r.maxTilt < 30.0f, "multi-kart",
                       railing ? "wall pin @20 vs 0.2m railing" : "wall pin @20 vs wall", impl,
                       "pen pinned=%.4fm pusher=%.4fm tunnelled=%d min centre-to-face=%.3fm (r %.2f) residual kart-kart pen=%.3fm maxRise=%.2fm maxTilt=%.0f",
                       r.maxPenTarget, r.maxPenPusher, r.tunnelled, r.minFaceDist, defaultDef().chassisRadius, r.maxPairPen, r.maxRise, r.maxTilt);
            }

    if (want("headon"))
        for (Impl impl : impls) {
            struct Case { float v, off; const char* name; } cases[] = {
                {20, 0.0f, "head-on 2x top (40 m/s closing)"}, {20, 0.6f, "head-on 2x top, 0.6m offset"},
                {25, 0.0f, "head-on 50 m/s closing (boost)"}, {40, 0.0f, "head-on 80 m/s closing (hard clamp)"}};
            for (const Case& c : cases) {
                HeadOnRun r = runHeadOn(impl, c.v, c.off);
                report(!r.tunnelled, "multi-kart", c.name, impl, "tunnelled=%d residual pen=%.3fm peak speed after=%.1fm/s swept-normal contacts=%lld",
                       r.tunnelled, r.maxPairPen, r.maxSpeedAfter, (long long)r.ccdFixes);
            }
        }

    if (want("pileup"))
        for (Impl impl : impls)
            for (bool hold : {false, true}) {
                PileRun r = runPileUp(impl, hold, nullptr);
                report(r.resolveTime <= 0.5f && r.maxSpeedAfter <= 25.0f, "multi-kart",
                       hold ? "8-kart pile-up, throttle held" : "8-kart pile-up, throttle released", impl,
                       "resolve=%.3fs (pen<2cm) peak speed after=%.1fm/s (planar %.1f, limit 25) max rise=%.2fm end pen=%.3fm",
                       r.resolveTime, r.maxSpeedAfter, r.maxPlanarAfter, r.maxRise, r.maxPenEnd);
            }

    if (want("determinism"))
        for (int site : {0, 1}) { gSite = site; for (Impl impl : impls) determinism(impl); }

    if (want("rollback"))
        for (int site : {0, 1}) { gSite = site; for (Impl impl : impls) rollback(impl, false); }
    if (want("rollback") || want("pinrollback"))
        for (Impl impl : impls) rollbackPin(impl);
    if (want("walls") || want("corner"))
        for (Impl impl : impls) insideCorner(impl);
    if (want("rollback") || want("controls"))
        for (int site : {0, 1}) { gSite = site; rollback(Impl::B_Own, true); }
    gSite = 0;
    if (want("dense"))
        for (Impl impl : impls) denseContacts(impl, 256);
    if (want("dense")) denseContacts(Impl::A_CV, 64);

    if (want("permute"))
        for (Impl impl : impls) {
            const int perm[8] = {5, 2, 7, 0, 3, 6, 1, 4};
            PileRun a = runPileUp(impl, true, nullptr), b = runPileUp(impl, true, perm);
            int diff = 0;
            float maxErr = 0;
            for (int s = 0; s < 8; ++s) {
                uint8_t x[sizeof(KartState)], y[sizeof(KartState)];
                serialiseKart(a.finalK[perm[s]], x, sizeof(x));
                serialiseKart(b.finalK[s], y, sizeof(y));
                if (std::memcmp(x, y, sizeof(x)) != 0) ++diff;
                maxErr = std::fmax(maxErr, (pos(a.finalK[perm[s]]) - pos(b.finalK[s])).Length());
            }
            int coolDiff = 0;
            for (int i = 0; i < 8; ++i)
                for (int j = 0; j < 8; ++j)
                    if (a.cooldown[perm[i]][perm[j]] != b.cooldown[i][j]) ++coolDiff;
            report(diff == 0 && coolDiff == 0, "phase-major", "pile-up, permuted kart ids", impl,
                   "karts differing bitwise=%d/8 cooldown cells differing=%d max pos diff=%.2e m", diff, coolDiff, maxErr);
            for (int which = 0; which < 3; ++which) {
                TwoKartRun p = which == 0 ? runLedgePush(impl, 20, false) : runWallPin(impl, which == 2, false);
                TwoKartRun q = which == 0 ? runLedgePush(impl, 20, true) : runWallPin(impl, which == 2, true);
                int d2 = 0;
                for (int s = 0; s < 2; ++s) {
                    uint8_t x[sizeof(KartState)], y[sizeof(KartState)];
                    serialiseKart(p.finalK[s], x, sizeof(x));
                    serialiseKart(q.finalK[s], y, sizeof(y));
                    if (std::memcmp(x, y, sizeof(x)) != 0) ++d2;
                }
                const char* nm[3] = {"ledge push @20, swapped ids", "wall pin (wall), swapped ids", "wall pin (railing), swapped ids"};
                report(d2 == 0 && p.cooldown == q.cooldown, "phase-major", nm[which], impl, "karts differing bitwise=%d/2", d2);
            }
        }

    std::printf("SUMMARY pass=%d fail=%d\n", gPass, gFail);
    return gFail == 0 ? 0 : 1;
}
