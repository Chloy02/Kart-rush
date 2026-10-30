// Spike S1 - phase-major kart step (ADR-003):
//   1 inputs -> 2 drive/forces (from start-of-tick state) -> 3 arena sweep -> 4 kart-vs-kart (Jacobi,
//   swept separations, scripted bumps) -> 5 entities (swept) -> 6 damage + timers.
// Each phase runs for all karts before the next starts; nothing within a phase reads another kart's
// output of the same phase, and pair sums are accumulated in integers so kart id order never matters.
#include "sim.h"

#include "quant.h"

#include <algorithm>

namespace s1 {

namespace {

const Vec3 kWorldUp(0.0f, 1.0f, 0.0f);

struct KartScratch {
    Vec3 startPos;
    Vec3 disp;
    int wheelContacts;
    bool wasAirborne;
};

struct DamageEvent {
    int kart;
    int damage;
    int attacker;
};

float springK(const HandlingDef& d) // per corner, per unit mass: 4k = w^2
{
    float w = 2.0f * JPH::JPH_PI * d.springHz;
    return 0.25f * w * w;
}
float springC(const HandlingDef& d, float ratio) // 4c = 2 zeta w
{
    float w = 2.0f * JPH::JPH_PI * d.springHz;
    return 0.5f * ratio * w;
}

Vec3 invInertia(const HandlingDef& d, Quat q, Vec3 torqueWorld)
{
    Vec3 tl = q.Conjugated() * torqueWorld;
    Vec3 al(tl.GetX() / d.inertiaX, tl.GetY() / d.inertiaY, tl.GetZ() / d.inertiaZ);
    return q * al;
}

struct Probe {
    bool contact = false;
    bool near = false;
    float compression = 0.0f;
    Vec3 normal = kWorldUp;
};

Probe probeWheel(World& w, Vec3 hardpoint, Vec3 up)
{
    const HandlingDef& d = w.def;
    float castLen = d.restLength + d.probeExtra;
    HitList hl;
    w.arena->castShape(w.arena->wheelShape(), Quat::sIdentity(), hardpoint, up * -castLen, hl, false);
    w.diag.hitOverflow += hl.overflow;
    Probe p;
    for (int i = 0; i < hl.count; ++i) {
        const Hit& h = hl.hits[i];
        if (h.fraction <= 0.0f) continue;      // starts overlapping: no usable distance (chassis sweep owns penetration)
        if (h.normal.Dot(up) < 0.2f) continue; // walls and undersides are not ground
        float dist = h.fraction * castLen;
        p.normal = h.normal;
        if (dist <= d.restLength) {
            p.contact = true;
            p.compression = std::min(d.restLength - dist, d.maxCompression);
        } else {
            p.near = true;
        }
        break;
    }
    return p;
}

bool liveKart(const KartState& k) { return k.active != 0 && k.life == (int32_t)Life::Driving; }

// Canonical pair order from intrinsic state (position), never from the kart id.
bool keyLess(const KartState& a, const KartState& b)
{
    if (a.pos[0] != b.pos[0]) return a.pos[0] < b.pos[0];
    if (a.pos[2] != b.pos[2]) return a.pos[2] < b.pos[2];
    return a.pos[1] < b.pos[1];
}

struct PairContact {
    bool hit = false;
    Vec3 n = Vec3::sZero(); // from A to B
    float pen = 0.0f;
};

PairContact pairContact(const HandlingDef& d, const KartState& A, const KartState& B)
{
    Vec3 a0, a1, b0, b1, c1, c2;
    kartSegment(d, A, a0, a1);
    kartSegment(d, B, b0, b1);
    float dist = segSegClosest(a0, a1, b0, b1, c1, c2);
    float rr = 2.0f * d.chassisRadius;
    PairContact pc;
    if (dist >= rr) return pc;
    pc.hit = true;
    pc.n = dist > 1.0e-5f ? (c2 - c1) / dist : horiz(V(B.pos) - V(A.pos)).NormalizedOr(Vec3(1, 0, 0));
    pc.pen = rr - dist;
    return pc;
}

// Fast approach: closest points at the END of the tick degenerate once the capsule segments overlap
// along their axes (relative motion > ~0.9 m/tick), giving an arbitrary perpendicular normal. For pairs
// that were apart at the start of the tick, sub-step the relative motion to the first overlap, take the
// normal from the last separated sub-step (well defined) and the depth along it from an SAT projection
// of the end-of-tick capsules. Covers complete pass-through within one tick as well.
PairContact sweptPairContact(const HandlingDef& d, const KartState& A, const KartState& B, Vec3 startA, Vec3 startB,
                             bool& usedSweep)
{
    usedSweep = false;
    Vec3 dA = V(A.pos) - startA, dB = V(B.pos) - startB;
    float rel = (dB - dA).Length();
    PairContact end = pairContact(d, A, B);
    if (rel < 0.8f * d.chassisRadius) return end; // slow: discrete closest points are reliable
    KartState As = A, Bs = B;
    store(As.pos, startA);
    store(Bs.pos, startB);
    if (pairContact(d, As, Bs).hit) return end;   // persistent contact
    const float rr = 2.0f * d.chassisRadius;
    int steps = (int)(rel / (0.5f * d.chassisRadius)) + 1;
    Vec3 prevN = Vec3::sZero();
    for (int i = 0; i <= steps; ++i) {
        float f = (float)i / (float)steps;
        store(As.pos, startA + dA * f);
        store(Bs.pos, startB + dB * f);
        Vec3 a0, a1, b0, b1, c1, c2;
        kartSegment(d, As, a0, a1);
        kartSegment(d, Bs, b0, b1);
        float dist = segSegClosest(a0, a1, b0, b1, c1, c2);
        if (dist >= rr) { prevN = (c2 - c1) / dist; continue; }
        if (i == 0) return end;
        // First overlap at sub-step i: SAT depth of the end-of-tick capsules along prevN.
        kartSegment(d, A, a0, a1);
        kartSegment(d, B, b0, b1);
        float maxA = std::max(a0.Dot(prevN), a1.Dot(prevN)) + d.chassisRadius;
        float minB = std::min(b0.Dot(prevN), b1.Dot(prevN)) - d.chassisRadius;
        PairContact pc;
        if (maxA - minB <= 0.0f) return pc;        // touched mid-tick but separated along n by the end
        pc.hit = true;
        pc.n = prevN;
        pc.pen = maxA - minB;
        usedSweep = true;
        return pc;
    }
    return end;
}

float pointSegDist(Vec3 p, Vec3 a, Vec3 b)
{
    Vec3 ab = b - a;
    float denom = ab.Dot(ab);
    float t = denom > 1.0e-12f ? clampf((p - a).Dot(ab) / denom, 0.0f, 1.0f) : 0.0f;
    return (p - (a + ab * t)).Length();
}

// Earliest t in [0,1] where a sphere moving p0 -> p0+dv touches capsule (a,b) of radius R.
bool sweptSphereCapsule(Vec3 p0, Vec3 dv, Vec3 a, Vec3 b, float R, float& tHit)
{
    if (pointSegDist(p0, a, b) <= R) { tHit = 0.0f; return true; }
    Vec3 c1, c2;
    float s = 0.0f;
    if (segSegClosest(p0, p0 + dv, a, b, c1, c2, &s) > R) return false;
    float lo = 0.0f, hi = s; // f(lo) > R >= f(hi); distance along a ray to a convex set is convex
    for (int i = 0; i < 14; ++i) {
        float mid = 0.5f * (lo + hi);
        if (pointSegDist(p0 + dv * mid, a, b) <= R) hi = mid; else lo = mid;
    }
    tHit = hi;
    return true;
}

// ---- Phase 2: drive and forces (reads only this kart's start-of-tick state + static arena) ----
void phaseDrive(World& w, int i, const InputCmd& cmd, KartScratch& ks)
{
    const HandlingDef& d = w.def;
    KartState& k = w.s.karts[i];
    Vec3 p = V(k.pos), v = V(k.vel), om = V(k.angVel);
    Quat q = Q(k.rot);
    ks.startPos = p;
    Vec3 up = q.RotateAxisY(), fwd = q.RotateAxisZ();
    bool canDrive = k.stunTicks == 0 && k.freezeTicks == 0;
    float steer = canDrive ? (float)cmd.steer / 127.0f : 0.0f;
    float thr = canDrive ? (float)cmd.throttle / 127.0f : 0.0f;
    ks.wasAirborne = (k.flags & 0xFu) == 0;

    const float kS = springK(d), cBump = springC(d, d.dampingRatio), cRebound = springC(d, d.reboundRatio);
    Vec3 accel(0.0f, -d.gravity, 0.0f);
    Vec3 torque = Vec3::sZero(), angAccel = Vec3::sZero();
    int nContact = 0;
    bool near = false;
    Vec3 nSum = Vec3::sZero();
    uint32_t flags = 0;
    const float hx[kNumWheels] = {-d.hardpointX, d.hardpointX, -d.hardpointX, d.hardpointX};
    const float hz[kNumWheels] = {d.hardpointZ, d.hardpointZ, -d.hardpointZ, -d.hardpointZ};
    for (int wi = 0; wi < kNumWheels; ++wi) {
        Vec3 hp = p + q * Vec3(hx[wi], d.hardpointY, hz[wi]);
        Probe pr = probeWheel(w, hp, up);
        float comp = pr.contact ? pr.compression : 0.0f;
        float compVel = (comp - k.susp[wi]) / kDt;
        float f = pr.contact ? kS * comp + (compVel > 0.0f ? cBump : cRebound) * compVel : 0.0f;
        if (f < 0.0f) f = 0.0f; // springs push, never pull
        Vec3 fv = up * f;
        accel += fv;
        torque += (hp - p).Cross(fv);
        k.susp[wi] = comp;
        if (pr.contact) {
            ++nContact;
            nSum += pr.normal;
            flags |= 1u << wi;
        }
        near = near || pr.near;
    }
    Vec3 gN = nContact > 0 ? nSum.Normalized() : kWorldUp;

    if (nContact >= 2) {
        flags |= kGrounded;
        Vec3 fwdG = (fwd - gN * fwd.Dot(gN)).NormalizedOr(fwd);
        Vec3 rightG = gN.Cross(fwdG);
        float vF = v.Dot(fwdG);
        float top = k.boostTicks > 0 ? d.boostTopSpeed : d.topSpeed;
        float a = 0.0f;
        if (thr > 0.0f) {
            if (vF < -0.5f) a = d.brakeDecel * thr;
            else if (vF < top) { float r = vF / top; a = thr * (d.accel0 * (1.0f - r * r) + d.dragCoeff * vF * vF); }
        } else if (thr < 0.0f) {
            float rev = d.reverseFrac * d.topSpeed;
            if (vF > 0.5f) a = d.brakeDecel * thr;
            else if (vF > -rev) { float r = vF / rev; a = thr * (0.6f * d.accel0 * (1.0f - r * r) + d.dragCoeff * vF * vF); }
        } else {
            a = -signf(vF) * std::min(absf(vF) / kDt, d.coastDecel);
        }
        v += fwdG * (a * kDt);

        // Steering: yaw rate from a turn-radius-by-speed table.
        float radius = curve(d.steerSpeeds, d.steerRadius, absf(vF));
        float yawTarget = steer * vF / radius;
        float yawNow = om.Dot(gN);
        float yawNew = yawNow + (yawTarget - yawNow) * std::min(1.0f, d.steerResponse * kDt);
        om += gN * (yawNew - yawNow);

        // Lateral grip from slip ratio side / (side + forward).
        vF = v.Dot(fwdG);
        float vS = v.Dot(rightG);
        float slip = absf(vS) / (absf(vS) + absf(vF) + 1.0e-3f);
        float grip = curve(d.slipX, d.gripY, slip) * (1.0f - d.throttleGripLoss * std::max(thr, 0.0f));
        float dv = std::min(absf(vS), grip * d.maxLateralAccel * kDt);
        v -= rightG * (signf(vS) * dv);

        accel -= gN * (d.downforce * absf(vF)); // speed-proportional downforce

        // Ground alignment stabiliser and forgiving landings.
        Vec3 omPR = om - gN * om.Dot(gN);
        angAccel += up.Cross(gN) * d.alignStiffness - omPR * d.alignDamping;
        if (ks.wasAirborne) om = gN * om.Dot(gN) + omPR * d.landingKeep;
    } else if (nContact == 0) {
        // Air: self-righting torque, pitch/roll limit, pull-to-ground when barely airborne.
        Vec3 axis = up.Cross(kWorldUp);
        Vec3 omPR = om - kWorldUp * om.Dot(kWorldUp);
        angAccel += axis * d.airRightStiffness - omPR * d.airRightDamping;
        float tilt = JPH::ACos(clampf(up.Dot(kWorldUp), -1.0f, 1.0f));
        if (tilt > d.airTiltLimit) {
            float al = axis.Length();
            Vec3 an = al > 1.0e-6f ? axis / al : fwd;
            float wInc = -om.Dot(an); // rotation about -an increases tilt
            if (wInc > 0.0f) om += an * wInc;
            angAccel += an * ((tilt - d.airTiltLimit) * 60.0f);
        }
        if (near && v.GetY() < 1.0f) accel -= kWorldUp * d.pullToGround;
    }

    // Integrate (semi-implicit Euler).
    v += accel * kDt;
    v -= v * (v.Length() * d.dragCoeff * kDt);
    om += (invInertia(d, q, torque) + angAccel) * kDt;
    om *= (1.0f - d.angularDamping * kDt);
    // Forgiving landing: after real airtime, cap the rebound along the ground normal for a moment.
    if (nContact >= 2 && ks.wasAirborne && k.airTicks >= d.landingMinAirTicks) k.landingTicks = d.landingAssistTicks;
    if (k.landingTicks > 0 && nContact > 0) {
        float vn = v.Dot(gN);
        if (vn > d.landingMaxRebound) v -= gN * (vn - d.landingMaxRebound);
    }
    Vec3 vh = horiz(v);
    float sh = vh.Length();
    if (sh > d.hardSpeedClamp) v = vh * (d.hardSpeedClamp / sh) + Vec3(0.0f, v.GetY(), 0.0f);
    if (v.GetY() < -d.maxFallSpeed) v.SetY(-d.maxFallSpeed);
    Quat wq(om.GetX(), om.GetY(), om.GetZ(), 0.0f);
    q = (q + (wq * q) * (0.5f * kDt)).Normalized();

    store(k.vel, v);
    store(k.angVel, om);
    store(k.rot, q);
    k.flags = flags;
    ks.disp = v * kDt;
    ks.wheelContacts = nContact;
}

// Velocity response to arena contacts: zero tangential friction, small penalty, push-away.
void respondToContacts(World& w, KartState& k, const SweepOut& so, bool impactResponse)
{
    const HandlingDef& d = w.def;
    Vec3 v = V(k.vel);
    bool wall = false;
    for (int c = 0; c < so.numContacts; ++c) {
        Vec3 n = so.contacts[c].normal;
        float vn = v.Dot(n);
        if (vn >= 0.0f) continue;
        v -= n * vn;
        if (absf(n.GetY()) < 0.7f) {
            wall = true;
            float impact = -vn;
            if (impactResponse && impact > 1.0f) {
                v *= 1.0f - d.wallPenalty * std::min(1.0f, impact / 10.0f);
                v += horiz(n).NormalizedOr(n) * std::min(d.wallPushMax, d.wallPushAway * impact);
            }
        } else {
            k.flags |= kChassisGround;
        }
    }
    if (wall) k.flags |= kWallContact;
    store(k.vel, v);
}

// ---- Phase 3: arena sweep ----
void phaseSweep(World& w, int i, KartScratch& ks)
{
    KartState& k = w.s.karts[i];
    SweepOut so;
    w.sweep->sweep(i, ks.startPos, Q(k.rot), ks.disp, so);
    w.diag.cvMaxHitsExceeded += so.maxHitsExceeded ? 1 : 0;
    w.diag.cvDupKeys += so.dupKeys;
    w.diag.hitOverflow += so.hitOverflow;
    w.diag.maxActiveContacts = std::max(w.diag.maxActiveContacts, so.activeContacts);
    store(k.pos, so.pos);
    respondToContacts(w, k, so, true);
    k.wallTicks = (k.flags & kWallContact) ? k.wallTicks + 1 : 0;
}

// ---- Phase 4: kart vs kart (Jacobi over pairs from the same post-sweep positions) ----
void phaseKartVsKart(World& w, const KartScratch* ks)
{
    const HandlingDef& d = w.def;
    WorldState& s = w.s;
    const int n = s.numKarts;
    w.diag.maxPairPenAfter = 0.0f;

    // (a) Contacts from post-sweep positions (with a crossing check against tunnelling) and the
    //     velocity response: momentum exchange with speed-dependent restitution + scripted bump.
    PairContact first[kMaxKarts][kMaxKarts];
    FixAcc3 dv[kMaxKarts];
    bool setCooldown[kMaxKarts][kMaxKarts] = {};
    bool bumped[kMaxKarts] = {};
    for (int i = 0; i < n; ++i)
        for (int j = i + 1; j < n; ++j) {
            if (!liveKart(s.karts[i]) || !liveKart(s.karts[j])) continue;
            int a = i, b = j;
            if (keyLess(s.karts[j], s.karts[i])) std::swap(a, b);
            const KartState& A = s.karts[a];
            const KartState& B = s.karts[b];
            bool swept = false;
            PairContact pc = sweptPairContact(d, A, B, ks[a].startPos, ks[b].startPos, swept);
            if (swept) ++w.diag.tunnelFixes;
            first[a][b] = pc;
            if (!pc.hit) continue;
            ++w.diag.kartContacts;
            Vec3 nimp = horiz(pc.n);
            float hl = nimp.Length();
            nimp = hl > 0.3f ? nimp / hl : pc.n; // push, never launch
            float vn = (V(B.vel) - V(A.vel)).Dot(nimp);
            if (vn >= 0.0f) continue;
            float closing = -vn;
            float e = lerpf(d.restitutionLow, d.restitutionHigh,
                            clampf((closing - d.restitutionV0) / (d.restitutionV1 - d.restitutionV0), 0.0f, 1.0f));
            float jn = 0.5f * (1.0f + e) * closing; // equal masses
            dv[a].add(nimp * -jn);
            dv[b].add(nimp * jn);
            if (s.pairCooldown[a][b] == 0 && closing > d.bumpMinClosing) {
                float kick = std::min(d.bumpKickMax, d.bumpKickBase + d.bumpKickGain * closing);
                dv[a].add(nimp * (-0.5f * kick));
                dv[b].add(nimp * (0.5f * kick));
                setCooldown[a][b] = setCooldown[b][a] = true;
                bumped[a] = bumped[b] = true;
                ++w.diag.bumps;
            }
        }
    for (int i = 0; i < n; ++i) {
        if (!dv[i].zero()) store(s.karts[i].vel, V(s.karts[i].vel) + dv[i].get());
        if (bumped[i]) s.karts[i].flags |= kBumped;
        for (int j = 0; j < n; ++j)
            if (setCooldown[i][j]) s.pairCooldown[i][j] = (uint8_t)d.bumpCooldownTicks;
    }

    // (b) Positional Jacobi iterations; each separation is swept against the arena.
    bool blocked[kMaxKarts] = {};
    for (int iter = 0; iter < d.jacobiIterations; ++iter) {
        FixAcc3 dp[kMaxKarts];
        bool any = false;
        for (int i = 0; i < n; ++i)
            for (int j = i + 1; j < n; ++j) {
                if (!liveKart(s.karts[i]) || !liveKart(s.karts[j])) continue;
                int a = i, b = j;
                if (keyLess(s.karts[j], s.karts[i])) std::swap(a, b);
                PairContact pc = iter == 0 ? first[a][b] : pairContact(d, s.karts[a], s.karts[b]);
                if (!pc.hit || pc.pen <= d.separationSlop) continue;
                float wa = 0.5f, wb = 0.5f;
                if (blocked[a] && !blocked[b]) { wa = 0.0f; wb = 1.0f; }
                else if (blocked[b] && !blocked[a]) { wa = 1.0f; wb = 0.0f; }
                float corr = pc.pen - d.separationSlop;
                dp[a].add(pc.n * (-corr * wa));
                dp[b].add(pc.n * (corr * wb));
                any = true;
            }
        if (!any) break;
        for (int i = 0; i < n; ++i) {
            if (dp[i].zero()) continue;
            KartState& k = s.karts[i];
            Vec3 disp = dp[i].get();
            SweepOut so;
            w.sweep->sweep(i, V(k.pos), Q(k.rot), disp, so);
            w.diag.cvMaxHitsExceeded += so.maxHitsExceeded ? 1 : 0;
            w.diag.cvDupKeys += so.dupKeys;
            w.diag.hitOverflow += so.hitOverflow;
            Vec3 moved = so.pos - V(k.pos);
            blocked[i] = moved.Length() < 0.5f * disp.Length();
            store(k.pos, so.pos);
            respondToContacts(w, k, so, false);
        }
    }
    for (int i = 0; i < n; ++i)
        for (int j = i + 1; j < n; ++j)
            if (liveKart(s.karts[i]) && liveKart(s.karts[j]))
                w.diag.maxPairPenAfter = std::max(w.diag.maxPairPenAfter, kartPairPenetration(d, s.karts[i], s.karts[j]));
}

// ---- Phase 5: entities (swept vs arena and vs kart capsules) ----
int phaseEntities(World& w, const KartScratch* ks, DamageEvent* events)
{
    const HandlingDef& d = w.def;
    WorldState& s = w.s;
    int nEvents = 0;
    HitList hl;
    for (int e = 0; e < kMaxEntities; ++e) {
        EntityState& en = s.ents[e];
        if (!en.active) continue;
        Vec3 p = V(en.pos), v = V(en.vel);
        bool bouncer = en.kind == (int32_t)EntityKind::Bouncer;
        v.SetY(v.GetY() - (bouncer ? 0.5f * d.gravity : d.projectileGravity) * kDt);
        Vec3 dd = v * kDt;
        float tArena = 2.0f;
        Vec3 nArena = kWorldUp;
        w.arena->castShape(w.arena->sphereShape(en.radius), Quat::sIdentity(), p, dd, hl, false);
        w.diag.hitOverflow += hl.overflow;
        for (int h = 0; h < hl.count; ++h)
            if (hl.hits[h].normal.Dot(dd) < 0.0f) { tArena = hl.hits[h].fraction; nArena = hl.hits[h].normal; break; }
        float tKart = 2.0f;
        int kartHit = -1;
        for (int i = 0; i < s.numKarts; ++i) {
            const KartState& k = s.karts[i];
            if (!liveKart(k)) continue;
            Vec3 a, b;
            kartSegment(d, k, a, b);
            Vec3 back = V(k.pos) - ks[i].startPos; // kart frame at start of tick
            float t;
            if (sweptSphereCapsule(p, dd - back, a - back, b - back, en.radius + d.chassisRadius, t) && t < tKart) {
                tKart = t;
                kartHit = i;
            }
        }
        if (kartHit >= 0 && tKart <= tArena) {
            if (nEvents < kMaxEntities) events[nEvents++] = DamageEvent{kartHit, en.damage, en.owner};
            ++s.entityHits;
            if (!bouncer) { en.active = 0; continue; }
        }
        if (tArena <= 1.0f) {
            if (!bouncer) { en.active = 0; continue; }
            p += dd * tArena + nArena * 0.001f;
            v -= nArena * (2.0f * v.Dot(nArena));
            ++en.bounces;
        } else {
            p += dd;
        }
        store(en.pos, p);
        store(en.vel, v);
        if (--en.ticksLeft <= 0) en.active = 0;
    }
    return nEvents;
}

// ---- Phase 6: damage applied simultaneously, timers, life cycle ----
void phaseLife(World& w, const DamageEvent* events, int nEvents)
{
    WorldState& s = w.s;
    for (int e = 0; e < nEvents; ++e) {
        KartState& k = s.karts[events[e].kart];
        if (k.invulnTicks > 0) continue;
        k.health -= events[e].damage;
        k.lastAttacker = events[e].attacker;
        k.lastAttackTick = s.tick;
    }
    for (int i = 0; i < s.numKarts; ++i) {
        KartState& k = s.karts[i];
        if (!k.active) continue;
        auto dec = [](int32_t& t) { if (t > 0) --t; };
        dec(k.boostTicks); dec(k.landingTicks); dec(k.stunTicks); dec(k.freezeTicks); dec(k.invulnTicks); dec(k.weaponCooldown);
        k.airTicks = (k.flags & 0xFu) ? 0 : k.airTicks + 1;
        if (k.life == (int32_t)Life::Driving && k.health <= 0) {
            k.life = (int32_t)Life::Wrecked; // wreck animation is cosmetic, never simulated
            k.respawnTicks = 180;
        } else if (k.life == (int32_t)Life::Wrecked && --k.respawnTicks <= 0) {
            k.life = (int32_t)Life::Driving;
            k.health = 100;
            k.invulnTicks = 120;
        }
    }
    for (int i = 0; i < kMaxKarts; ++i)
        for (int j = 0; j < kMaxKarts; ++j)
            if (s.pairCooldown[i][j] > 0) --s.pairCooldown[i][j];
}

} // namespace

float restCompression(const HandlingDef& d) { return d.gravity / (4.0f * springK(d)); }
float rideHeight(const HandlingDef& d) { return d.restLength + d.wheelRadius - restCompression(d) - d.hardpointY; }

void kartSegment(const HandlingDef& d, const KartState& k, Vec3& a, Vec3& b)
{
    Vec3 ax = Q(k.rot).RotateAxisZ() * d.chassisHalfLen;
    Vec3 p = V(k.pos);
    a = p - ax;
    b = p + ax;
}

// Ericson, Real-Time Collision Detection, 5.1.9.
float segSegClosest(Vec3 p1, Vec3 q1, Vec3 p2, Vec3 q2, Vec3& c1, Vec3& c2, float* sOut)
{
    const float eps = 1.0e-9f;
    Vec3 d1 = q1 - p1, d2 = q2 - p2, r = p1 - p2;
    float a = d1.Dot(d1), e = d2.Dot(d2), f = d2.Dot(r);
    float s, t;
    if (a <= eps && e <= eps) {
        s = t = 0.0f;
    } else if (a <= eps) {
        s = 0.0f;
        t = clampf(f / e, 0.0f, 1.0f);
    } else {
        float c = d1.Dot(r);
        if (e <= eps) {
            t = 0.0f;
            s = clampf(-c / a, 0.0f, 1.0f);
        } else {
            float b = d1.Dot(d2);
            float denom = a * e - b * b;
            s = denom != 0.0f ? clampf((b * f - c * e) / denom, 0.0f, 1.0f) : 0.0f;
            t = (b * s + f) / e;
            if (t < 0.0f) { t = 0.0f; s = clampf(-c / a, 0.0f, 1.0f); }
            else if (t > 1.0f) { t = 1.0f; s = clampf((b - c) / a, 0.0f, 1.0f); }
        }
    }
    c1 = p1 + d1 * s;
    c2 = p2 + d2 * t;
    if (sOut != nullptr) *sOut = s;
    return (c2 - c1).Length();
}

float kartPairPenetration(const HandlingDef& d, const KartState& a, const KartState& b)
{
    Vec3 a0, a1, b0, b1, c1, c2;
    kartSegment(d, a, a0, a1);
    kartSegment(d, b, b0, b1);
    float dist = segSegClosest(a0, a1, b0, b1, c1, c2);
    return std::max(0.0f, 2.0f * d.chassisRadius - dist);
}

void worldInit(World& w, const HandlingDef& def, Arena* arena, ArenaSweep* sweep)
{
    w.def = def;
    w.arena = arena;
    w.sweep = sweep;
    std::memset(&w.s, 0, sizeof(w.s));
    w.s.rng = 0x12345678u;
    w.quantisedAtTick = -1;
    w.diag = Diag{};
}

void placeKart(World& w, int slot, Vec3 pos, float yawRad, float speed, int boostTicks)
{
    KartState& k = w.s.karts[slot];
    std::memset(&k, 0, sizeof(k));
    Quat q = Quat::sRotation(kWorldUp, yawRad);
    store(k.pos, pos);
    store(k.rot, q);
    store(k.vel, q.RotateAxisZ() * speed);
    store(k.angVel, Vec3::sZero());
    for (float& c : k.susp) c = restCompression(w.def);
    k.flags = 0xFu | kGrounded;
    k.health = 100;
    k.boostTicks = boostTicks;
    k.life = (int32_t)Life::Driving;
    k.active = 1;
    w.sweep->resetKart(slot, pos, q);
}

int spawnKart(World& w, Vec3 pos, float yawRad, float speed, int boostTicks)
{
    S1_CHECK(w.s.numKarts < kMaxKarts, "too many karts");
    int slot = w.s.numKarts++;
    placeKart(w, slot, pos, yawRad, speed, boostTicks);
    return slot;
}

int spawnEntity(World& w, EntityKind kind, int owner, Vec3 pos, Vec3 vel, float radius, int ticks, int damage)
{
    int slotInTick = 0;
    for (int e = 0; e < kMaxEntities; ++e)
        if (w.s.ents[e].active && (int32_t)((w.s.ents[e].id >> 8) & 0xFFFFu) == (w.s.tick & 0xFFFF)) ++slotInTick;
    for (int e = 0; e < kMaxEntities; ++e) {
        EntityState& en = w.s.ents[e];
        if (en.active) continue;
        std::memset(&en, 0, sizeof(en));
        store(en.pos, pos);
        store(en.vel, vel);
        en.radius = radius;
        en.id = ((uint32_t)owner << 24) | (((uint32_t)w.s.tick & 0xFFFFu) << 8) | (uint32_t)slotInTick;
        en.owner = owner;
        en.kind = (int32_t)kind;
        en.ticksLeft = ticks;
        en.active = 1;
        en.damage = damage;
        return e;
    }
    return -1;
}

size_t snapshotTick(World& w, uint8_t* out, size_t cap)
{
    uint8_t buf[kQuantCap];
    size_t n = quantiseWorld(w.s, buf, sizeof(buf));
    dequantiseWorld(buf, n, w.s);
    if (w.canonicaliseHidden)
        for (int i = 0; i < w.s.numKarts; ++i)
            if (w.s.karts[i].active) w.sweep->canonicalise(i, V(w.s.karts[i].pos), Q(w.s.karts[i].rot));
    w.quantisedAtTick = w.s.tick;
    if (out != nullptr) {
        S1_CHECK(n <= cap, "snapshot buffer too small");
        std::memcpy(out, buf, n);
    }
    return n;
}

void step(World& w, const InputCmd* inputs)
{
    pinFloatingPoint(); // ADR-002 rule 4
    WorldState& s = w.s;
    KartScratch ks[kMaxKarts];
    // Phases 1+2: inputs, drive and forces.
    for (int i = 0; i < s.numKarts; ++i) {
        KartState& k = s.karts[i];
        if (!liveKart(k)) { ks[i] = KartScratch{V(k.pos), Vec3::sZero(), 0, false}; continue; }
        phaseDrive(w, i, inputs[i], ks[i]);
    }
    // Phase 3: arena sweep.
    for (int i = 0; i < s.numKarts; ++i)
        if (liveKart(s.karts[i])) phaseSweep(w, i, ks[i]);
    // Phase 4: kart vs kart.
    phaseKartVsKart(w, ks);
    // Phase 5: entities; phase 6: simultaneous damage, timers, life cycle.
    DamageEvent events[kMaxEntities];
    int nEvents = phaseEntities(w, ks, events);
    phaseLife(w, events, nEvents);
    ++s.tick;
}

void advance(World& w, const InputCmd* inputs)
{
    if (w.quantise && (w.s.tick % 2) == 0 && w.quantisedAtTick != w.s.tick) snapshotTick(w);
    step(w, inputs);
}

size_t serialiseKart(const KartState& k, uint8_t* buf, size_t cap)
{
    ByteWriter o{buf, cap};
    for (float f : k.pos) o.f32(f);
    for (float f : k.rot) o.f32(f);
    for (float f : k.vel) o.f32(f);
    for (float f : k.angVel) o.f32(f);
    for (float f : k.susp) o.f32(f);
    o.u32(k.flags); o.i32(k.airTicks); o.i32(k.wallTicks); o.i32(k.landingTicks);
    o.i32(k.boostTicks); o.i32(k.stunTicks); o.i32(k.freezeTicks); o.i32(k.invulnTicks); o.i32(k.respawnTicks);
    o.i32(k.health); o.i32(k.weapon); o.i32(k.ammo); o.i32(k.charge); o.i32(k.weaponCooldown);
    o.i32(k.lastAttacker); o.i32(k.lastAttackTick); o.i32(k.life); o.i32(k.surface); o.i32(k.active);
    S1_CHECK(o.n == sizeof(KartState), "serialiseKart misses a field");
    return o.n;
}

size_t serialiseWorld(const WorldState& s, uint8_t* buf, size_t cap)
{
    ByteWriter o{buf, cap};
    o.i32(s.tick); o.i32(s.numKarts); o.u32(s.rng); o.i32(s.entityHits);
    for (const KartState& k : s.karts) { uint8_t tmp[sizeof(KartState)]; o.bytes(tmp, serialiseKart(k, tmp, sizeof(tmp))); }
    for (const EntityState& e : s.ents) {
        size_t start = o.n;
        for (float f : e.pos) o.f32(f);
        for (float f : e.vel) o.f32(f);
        o.f32(e.radius); o.u32(e.id); o.i32(e.owner); o.i32(e.kind); o.i32(e.ticksLeft); o.i32(e.active);
        o.i32(e.bounces); o.i32(e.damage);
        S1_CHECK(o.n - start == sizeof(EntityState), "serialiseWorld misses an entity field");
    }
    o.bytes(s.pairCooldown, sizeof(s.pairCooldown));
    S1_CHECK(o.n == sizeof(WorldState), "serialiseWorld misses a field");
    return o.n;
}

uint64_t hashState(const World& w)
{
    static uint8_t buf[sizeof(WorldState)];
    size_t n = serialiseWorld(w.s, buf, sizeof(buf));
    return fnv1a(buf, n);
}

uint64_t hashHidden(const World& w)
{
    uint64_t h = 1469598103934665603ull;
    if (!w.sweep->hasHiddenState()) return h;
    uint8_t blob[kHiddenBlobCap];
    for (int i = 0; i < w.s.numKarts; ++i) {
        size_t n = w.sweep->saveKart(i, blob, sizeof(blob));
        h = fnv1a(blob, n, h);
    }
    return h;
}

uint64_t hashFull(const World& w) { return hashState(w) ^ (hashHidden(w) * 0x9E3779B97F4A7C15ull); }

} // namespace s1
