// Spike S1 - scenario harness.
#include "scenarios.h"

#include <cmath>

namespace s1 {

HandlingDef& defaultDef()
{
    static HandlingDef d;
    return d;
}

Harness::Harness(Impl impl, const HandlingDef& def, ArenaOptions opt, bool shareArena)
{
    static std::unique_ptr<Arena> shared;
    const HandlingDef ref{};
    bool sameGeometry = def.chassisRadius == ref.chassisRadius && def.chassisHalfLen == ref.chassisHalfLen &&
                        def.wheelRadius == ref.wheelRadius;
    bool canShare = shareArena && sameGeometry && opt.optimizeBroadPhase && !opt.perturbBroadPhase;
    if (canShare) {
        if (!shared) shared = std::make_unique<Arena>(ref, ArenaOptions{});
        arena = shared.get();
    } else {
        ownedArena = std::make_unique<Arena>(def, opt);
        arena = ownedArena.get();
    }
    sweep = impl == Impl::A_CV ? makeSweepCharacterVirtual(*arena, def) : makeSweepOwn(*arena, def);
    worldInit(w, def, arena, sweep.get());
}

void takeSnapshot(World& w, Snapshot& snap)
{
    S1_CHECK(w.s.tick % 2 == 0, "snapshots are taken on even ticks");
    S1_CHECK(w.quantisedAtTick != w.s.tick, "state already quantised at this tick");
    snap.qn = snapshotTick(w, snap.q, sizeof(snap.q));
    for (int k = 0; k < w.s.numKarts; ++k) snap.blobN[k] = w.sweep->saveKart(k, snap.blob[k], kHiddenBlobCap);
    snap.tick = w.s.tick;
}

void restoreSnapshot(World& w, const Snapshot& snap, bool restoreHidden)
{
    std::memset(static_cast<void*>(&w.s), 0xCD, sizeof(w.s)); // poison: dequantise must write every field
    dequantiseWorld(snap.q, snap.qn, w.s);
    if (restoreHidden)
        for (int k = 0; k < w.s.numKarts; ++k) w.sweep->restoreKart(k, snap.blob[k], snap.blobN[k]);
    if (w.canonicaliseHidden)
        for (int k = 0; k < w.s.numKarts; ++k)
            if (w.s.karts[k].active) w.sweep->canonicalise(k, V(w.s.karts[k].pos), Q(w.s.karts[k].rot));
    w.quantisedAtTick = w.s.tick;
}

float tiltDeg(const KartState& k)
{
    float c = Q(k.rot).RotateAxisY().GetY();
    c = c > 1.0f ? 1.0f : (c < -1.0f ? -1.0f : c);
    return std::acos(c) * 57.29578f;
}
float planarSpeed(const KartState& k) { return std::sqrt(k.vel[0] * k.vel[0] + k.vel[2] * k.vel[2]); }
float speed(const KartState& k) { return V(k.vel).Length(); }
Vec3 pos(const KartState& k) { return V(k.pos); }
Vec3 vel(const KartState& k) { return V(k.vel); }

InputCmd InputGen::next(InputCmd prev)
{
    auto rnd = [this]() { s = s * 1664525u + 1013904223u; return s >> 8; };
    InputCmd c = prev;
    if (rnd() % 20 == 0) {
        uint32_t r = rnd() % 10;
        c.throttle = r < 7 ? 127 : (r < 9 ? 0 : -127);
    }
    if (rnd() % 8 == 0) c.steer = (int8_t)((int)(rnd() % 255) - 127);
    c.buttons = (uint8_t)(rnd() % 50 == 0 ? 1 : 0);
    return c;
}

namespace { constexpr float kPi = 3.14159265f; }

int gSite = 0;
const char* siteName() { return gSite == 0 ? "open" : "deck"; }
Vec3 siteCentre() { return gSite == 0 ? Vec3(layout::kOpenX, 0, 0) : Vec3(60.0f, 0, -40.0f); }
void setupMixed(Harness& h, int numEntities)
{
    float ride = rideHeight(h.w.def);
    for (int i = 0; i < 8; ++i) {
        if (gSite == 0)
            spawnKart(h.w, Vec3(layout::kOpenX - 9.0f + 6.0f * (float)(i % 4), ride, -6.0f + 12.0f * (float)(i / 4)),
                      (float)i * 0.8f, 8.0f);
        else
            spawnKart(h.w, Vec3(42.0f + 9.0f * (float)(i % 4), layout::kBridgeTop + ride, i < 4 ? -41.6f : -38.4f),
                      (i % 2) ? -kPi / 2 + 0.3f : kPi / 2 - 0.3f, 8.0f);
    }
    uint32_t r = 0xBADA55u;
    Vec3 c = siteCentre();
    for (int e = 0; e < numEntities; ++e) {
        auto rnd = [&]() { r = r * 1664525u + 1013904223u; return (float)(r >> 8) / 16777216.0f; };
        Vec3 p = gSite == 0 ? Vec3(c.GetX() - 20.0f + 40.0f * rnd(), 0.5f + 3.0f * rnd(), -20.0f + 40.0f * rnd())
                            : Vec3(c.GetX() - 20.0f + 40.0f * rnd(), 3.5f + 2.0f * rnd(), -42.5f + 5.0f * rnd());
        Vec3 v(-15.0f + 30.0f * rnd(), 2.0f + 6.0f * rnd(), -15.0f + 30.0f * rnd());
        spawnEntity(h.w, EntityKind::Bouncer, e % 8, p, v, 0.25f, 1 << 30, 0);
    }
}
// Inputs for tick t: random walk, herded toward the site centre so karts keep colliding.
void mixedInputs(Harness& h, Mixed& m, InputCmd* out)
{
    for (int i = 0; i < h.w.s.numKarts; ++i) {
        InputCmd c = m.gen[i].next(m.last[i]);
        const KartState& k = h.kart(i);
        Vec3 toC = siteCentre() - pos(k);
        toC.SetY(0);
        if (toC.Length() > (gSite == 0 ? 14.0f : 20.0f)) {
            Vec3 f = Q(k.rot).RotateAxisZ(), rgt = Q(k.rot).RotateAxisX();
            c.steer = rgt.Dot(toC) > 0 ? 127 : -127;
            if (f.Dot(toC) < 0 && c.throttle < 0) c.throttle = 127;
        }
        m.last[i] = c;
        out[i] = c;
    }
}
void initMixedGen(Mixed& m) { for (int i = 0; i < kMaxKarts; ++i) m.gen[i].s = 1000u + 77u * (uint32_t)i; }


} // namespace s1
