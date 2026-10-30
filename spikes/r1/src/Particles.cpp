#include "Particles.hpp"

#include "Arena.hpp"
#include "Geometry.hpp"
#include "Karts.hpp"

#include <raymath.h>

#include <algorithm>
#include <cmath>

namespace r1 {

namespace {
enum Kind { kExhaust, kDust, kVentSmoke, kFire, kFireSmoke };
}

void ParticleSystem::spawn(const P& p)
{
    if (static_cast<int>(ps_.size()) < kCapacity) ps_.push_back(p);
}

void ParticleSystem::emit(float& accum, float rate, float dt, Vector3 at, int kind)
{
    accum += rate * dt;
    while (accum >= 1.0f) {
        accum -= 1.0f;
        P p{};
        p.pos = {at.x + rng_.range(-0.1f, 0.1f), at.y, at.z + rng_.range(-0.1f, 0.1f)};
        switch (kind) {
        case kExhaust:
            p.vel = {rng_.range(-0.4f, 0.4f), rng_.range(0.6f, 1.1f), rng_.range(-0.4f, 0.4f)};
            p.size0 = 0.16f; p.size1 = 0.62f; p.life = rng_.range(1.1f, 1.7f);
            p.c0 = {238, 238, 246, 200}; p.c1 = {210, 210, 224, 0};
            p.drag = 1.2f; p.lift = 0.4f;
            break;
        case kDust:
            p.vel = {rng_.range(-0.8f, 0.8f), rng_.range(0.3f, 0.8f), rng_.range(-0.8f, 0.8f)};
            p.size0 = 0.2f; p.size1 = 0.75f; p.life = rng_.range(0.6f, 1.0f);
            p.c0 = {246, 226, 186, 150}; p.c1 = {236, 214, 170, 0};
            p.drag = 2.0f; p.lift = 0.0f;
            break;
        case kVentSmoke:
            p.vel = {rng_.range(-0.35f, 0.35f), rng_.range(1.6f, 2.4f), rng_.range(-0.35f, 0.35f)};
            p.size0 = 0.5f; p.size1 = 2.3f; p.life = rng_.range(2.8f, 3.8f);
            p.c0 = {104, 92, 108, 190}; p.c1 = {186, 176, 196, 0};
            p.drag = 0.35f; p.lift = 0.25f;
            break;
        case kFire:
            p.vel = {rng_.range(-0.5f, 0.5f), rng_.range(2.0f, 3.0f), rng_.range(-0.5f, 0.5f)};
            p.size0 = 0.55f; p.size1 = 0.12f; p.life = rng_.range(0.6f, 1.0f);
            p.c0 = {255, 230, 110, 255}; p.c1 = {255, 96, 40, 0};
            p.emissive = 1.0f; p.drag = 0.8f; p.lift = 0.5f;
            break;
        default:  // kFireSmoke
            p.pos.y += 0.8f;
            p.vel = {rng_.range(-0.3f, 0.3f), rng_.range(1.8f, 2.4f), rng_.range(-0.3f, 0.3f)};
            p.size0 = 0.4f; p.size1 = 1.8f; p.life = rng_.range(2.4f, 3.2f);
            p.c0 = {90, 84, 96, 170}; p.c1 = {170, 166, 180, 0};
            p.drag = 0.3f; p.lift = 0.2f;
            break;
        }
        spawn(p);
    }
}

void ParticleSystem::explosion(Vector3 at)
{
    // Cartoon blast: hot emissive fireball puffs, then a rolling smoke cloud.
    for (int i = 0; i < 90; i++) {
        P p{};
        const bool fire = i < 30;
        const Vector3 dir = Vector3Normalize({rng_.range(-1.0f, 1.0f), rng_.range(0.1f, 1.0f), rng_.range(-1.0f, 1.0f)});
        const float speed = fire ? rng_.range(3.5f, 7.0f) : rng_.range(1.5f, 4.0f);
        p.pos = Vector3Add(at, Vector3Scale(dir, rng_.range(0.0f, 0.6f)));
        p.vel = Vector3Add(Vector3Scale(dir, speed), {0.0f, fire ? 0.5f : 1.4f, 0.0f});
        if (fire) {
            p.size0 = rng_.range(0.6f, 0.9f); p.size1 = rng_.range(1.2f, 1.7f); p.life = rng_.range(0.55f, 0.9f);
            p.c0 = {255, 236, 120, 255}; p.c1 = {255, 92, 36, 0};
            p.emissive = 1.0f; p.drag = 3.0f; p.lift = 0.6f;
        } else {
            p.size0 = rng_.range(0.5f, 0.8f); p.size1 = rng_.range(1.6f, 2.3f); p.life = rng_.range(1.5f, 2.6f);
            const unsigned char g = static_cast<unsigned char>(rng_.irange(70, 110));
            p.c0 = {g, g, static_cast<unsigned char>(g + 12), 220}; p.c1 = {200, 196, 210, 0};
            p.drag = 1.6f; p.lift = 0.35f;
        }
        spawn(p);
    }
}

void ParticleSystem::update(float dt, float time, const Arena& arena, const KartSet& karts)
{
    (void)time;
    const size_t emitters = karts.karts.size() * 3 + arena.smokeVents.size() + arena.fireVents.size() * 2;
    if (accum_.size() != emitters) accum_.assign(emitters, 0.0f);
    size_t e = 0;
    for (size_t i = 0; i < karts.karts.size(); i++) {
        const Kart& k = karts.karts[i];
        emit(accum_[e++], 14.0f, dt, k.exhaust[0], kExhaust);
        emit(accum_[e++], 14.0f, dt, k.exhaust[1], kExhaust);
        emit(accum_[e++], 12.0f, dt, k.wheelsRear[i % 2], kDust);
    }
    for (const Vector3& v : arena.smokeVents) emit(accum_[e++], 40.0f, dt, v, kVentSmoke);
    for (const Vector3& v : arena.fireVents) {
        emit(accum_[e++], 70.0f, dt, v, kFire);
        emit(accum_[e++], 30.0f, dt, v, kFireSmoke);
    }
    nextBoom_ -= dt;
    while (nextBoom_ <= 0.0f && !karts.karts.empty()) {
        nextBoom_ += 0.25f;
        const Kart& k = karts.karts[rng_.next() % karts.karts.size()];
        explosion({k.position.x + rng_.range(-1.5f, 1.5f), k.position.y + 0.8f, k.position.z + rng_.range(-1.5f, 1.5f)});
    }

    for (P& p : ps_) {
        p.age += dt;
        const float damp = std::exp(-p.drag * dt);
        p.vel = Vector3Scale(p.vel, damp);
        p.vel.y += p.lift * dt;
        p.pos = Vector3Add(p.pos, Vector3Scale(p.vel, dt));
    }
    ps_.erase(std::remove_if(ps_.begin(), ps_.end(), [](const P& p) { return p.age >= p.life; }), ps_.end());
}

void ParticleSystem::buildInstances(Vector3 cameraPos, Vector3 cameraForward, std::vector<ParticleInstance>& out)
{
    // Back to front, so premultiplied alpha blending composites correctly.
    order_.clear();
    for (size_t i = 0; i < ps_.size(); i++)
        order_.push_back({Vector3DotProduct(Vector3Subtract(ps_[i].pos, cameraPos), cameraForward), static_cast<int>(i)});
    std::sort(order_.begin(), order_.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    out.clear();
    for (const auto& [depth, i] : order_) {
        if (depth < 0.2f) continue;  // behind the camera
        const P& p = ps_[static_cast<size_t>(i)];
        const float t = std::clamp(p.age / p.life, 0.0f, 1.0f);
        const float grow = std::sqrt(t);
        const Color c = mixColor(p.c0, p.c1, t * t);
        const float fade = (1.0f - t) * (1.0f - t);
        const unsigned char alpha = static_cast<unsigned char>(std::clamp(static_cast<float>(p.c0.a) * fade + 0.5f, 0.0f, 255.0f));
        out.push_back({p.pos.x, p.pos.y, p.pos.z, p.size0 + (p.size1 - p.size0) * grow, c.r, c.g, c.b, alpha, p.emissive * (1.0f - t)});
    }
}

} // namespace r1
