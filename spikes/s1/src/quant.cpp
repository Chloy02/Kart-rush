// Spike S1 - snapshot quantisation.
#include "quant.h"

#include <algorithm>
#include <cmath>

namespace s1 {

namespace {

constexpr float kPosScale = 1024.0f;
constexpr float kVelScale = 512.0f;
constexpr float kAngScale = 512.0f;
constexpr float kSuspScale = 4096.0f;
constexpr float kRadiusScale = 1024.0f;
constexpr float kInvSqrt2 = 0.70710678118654752f;

int32_t roundI(float x) { return (int32_t)std::floor(x + 0.5f); }
int16_t q16(float x, float scale)
{
    int32_t v = roundI(x * scale);
    return (int16_t)(v < -32767 ? -32767 : (v > 32767 ? 32767 : v));
}
uint16_t qu16(float x, float scale)
{
    int32_t v = roundI(x * scale);
    return (uint16_t)(v < 0 ? 0 : (v > 65535 ? 65535 : v));
}
uint16_t sat16(int32_t v) { return (uint16_t)(v < 0 ? 0 : (v > 65535 ? 65535 : v)); }

} // namespace

uint32_t packQuat(Quat q)
{
    float c[4] = {q.GetX(), q.GetY(), q.GetZ(), q.GetW()};
    int big = 0;
    for (int i = 1; i < 4; ++i)
        if (absf(c[i]) > absf(c[big])) big = i;
    float sign = c[big] < 0.0f ? -1.0f : 1.0f; // q and -q are the same rotation
    uint32_t packed = (uint32_t)big << 30;
    int shift = 20;
    for (int i = 0; i < 4; ++i) {
        if (i == big) continue;
        float v = clampf(c[i] * sign, -kInvSqrt2, kInvSqrt2);
        int32_t code = roundI((v + kInvSqrt2) / (2.0f * kInvSqrt2) * 1023.0f);
        code = code < 0 ? 0 : (code > 1023 ? 1023 : code);
        packed |= (uint32_t)code << shift;
        shift -= 10;
    }
    return packed;
}

Quat unpackQuat(uint32_t packed)
{
    int big = (int)(packed >> 30);
    float c[4];
    float sum = 0.0f;
    int shift = 20;
    for (int i = 0; i < 4; ++i) {
        if (i == big) continue;
        float code = (float)((packed >> shift) & 1023u);
        c[i] = code / 1023.0f * (2.0f * kInvSqrt2) - kInvSqrt2;
        sum += c[i] * c[i];
        shift -= 10;
    }
    c[big] = sqrtf_det(std::max(0.0f, 1.0f - sum));
    return Quat(c[0], c[1], c[2], c[3]).Normalized();
}

size_t quantiseWorld(const WorldState& s, uint8_t* buf, size_t cap)
{
    ByteWriter o{buf, cap};
    o.i32(s.tick);
    o.u8((uint8_t)s.numKarts);
    o.u32(s.rng);
    o.i32(s.entityHits);
    for (const KartState& k : s.karts) {
        o.u8((uint8_t)k.active);
        if (!k.active) continue;
        for (float f : k.pos) o.i32(roundI(f * kPosScale));
        o.u32(packQuat(Q(k.rot)));
        for (float f : k.vel) o.i16(q16(f, kVelScale));
        for (float f : k.angVel) o.i16(q16(f, kAngScale));
        for (float f : k.susp) o.u16(qu16(f, kSuspScale));
        o.u8((uint8_t)k.flags);
        o.u16(sat16(k.airTicks)); o.u16(sat16(k.wallTicks)); o.u8((uint8_t)k.landingTicks);
        o.u16(sat16(k.boostTicks)); o.u16(sat16(k.stunTicks)); o.u16(sat16(k.freezeTicks));
        o.u16(sat16(k.invulnTicks)); o.u16(sat16(k.respawnTicks));
        o.i16((int16_t)k.health); o.u8((uint8_t)k.weapon); o.u8((uint8_t)k.ammo);
        o.u16(sat16(k.charge)); o.u16(sat16(k.weaponCooldown));
        o.u8((uint8_t)(int8_t)k.lastAttacker); o.i32(k.lastAttackTick);
        o.u8((uint8_t)k.life); o.u8((uint8_t)k.surface);
    }
    for (const EntityState& e : s.ents) {
        o.u8((uint8_t)e.active);
        if (!e.active) continue;
        for (float f : e.pos) o.i32(roundI(f * kPosScale));
        for (float f : e.vel) o.i16(q16(f, kVelScale));
        o.u16(qu16(e.radius, kRadiusScale));
        o.u32(e.id); o.u8((uint8_t)e.owner); o.u8((uint8_t)e.kind); o.u16(sat16(e.ticksLeft));
        o.u8((uint8_t)e.bounces); o.u16(sat16(e.damage));
    }
    for (int i = 0; i < kMaxKarts; ++i)
        for (int j = i + 1; j < kMaxKarts; ++j) o.u8(s.pairCooldown[i][j]);
    return o.n;
}

void dequantiseWorld(const uint8_t* buf, size_t n, WorldState& out)
{
    ByteReader in{buf, n};
    out.tick = in.i32();
    out.numKarts = in.u8();
    out.rng = in.u32();
    out.entityHits = in.i32();
    for (KartState& k : out.karts) {
        k.active = in.u8();
        if (!k.active) { k = KartState{}; continue; } // value-init: every field zero
        for (float& f : k.pos) f = (float)in.i32() / kPosScale;
        store(k.rot, unpackQuat(in.u32()));
        for (float& f : k.vel) f = (float)in.i16() / kVelScale;
        for (float& f : k.angVel) f = (float)in.i16() / kAngScale;
        for (float& f : k.susp) f = (float)in.u16() / kSuspScale;
        k.flags = in.u8();
        k.airTicks = in.u16(); k.wallTicks = in.u16(); k.landingTicks = in.u8();
        k.boostTicks = in.u16(); k.stunTicks = in.u16(); k.freezeTicks = in.u16();
        k.invulnTicks = in.u16(); k.respawnTicks = in.u16();
        k.health = in.i16(); k.weapon = in.u8(); k.ammo = in.u8();
        k.charge = in.u16(); k.weaponCooldown = in.u16();
        k.lastAttacker = (int8_t)in.u8(); k.lastAttackTick = in.i32();
        k.life = in.u8(); k.surface = in.u8();
    }
    for (EntityState& e : out.ents) {
        e.active = in.u8();
        if (!e.active) {
            for (float& f : e.pos) f = 0.0f;
            for (float& f : e.vel) f = 0.0f;
            e.radius = 0.0f; e.id = 0; e.owner = 0; e.kind = 0; e.ticksLeft = 0; e.bounces = 0; e.damage = 0;
            continue;
        }
        for (float& f : e.pos) f = (float)in.i32() / kPosScale;
        for (float& f : e.vel) f = (float)in.i16() / kVelScale;
        e.radius = (float)in.u16() / kRadiusScale;
        e.id = in.u32(); e.owner = in.u8(); e.kind = in.u8(); e.ticksLeft = in.u16();
        e.bounces = in.u8(); e.damage = in.u16();
    }
    for (int i = 0; i < kMaxKarts; ++i) {
        out.pairCooldown[i][i] = 0;
        for (int j = i + 1; j < kMaxKarts; ++j) out.pairCooldown[i][j] = out.pairCooldown[j][i] = in.u8();
    }
    S1_CHECK(in.pos == n, "dequantise length mismatch");
}

} // namespace s1
