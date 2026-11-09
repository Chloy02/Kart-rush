// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/tools/MixedScenario.hpp"

#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/world/EntityState.hpp"
#include "sim/world/EntityStore.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>

namespace kr::sim {

namespace {

constexpr float kKartSpeed = 8.0f; // m/s, S1's
constexpr uint16_t kBenchTicksLeft = 65535;

// How the 64 entity slots divide among the kinds, from the caps, so that the caps are met exactly when full.
constexpr int kBouncerCount = kMaxKarts * kMaxProjectilesPerOwner; // 32, every owner at its projectile cap
constexpr int kMineCount = kMaxKarts * kMaxTrapsPerOwner;          // 24
constexpr int kTurretCount = kMaxKarts * kMaxDeployablesPerOwner;  // 8
static_assert(kBouncerCount + kMineCount + kTurretCount == kMaxEntities);

// S1 setupMixed's karts. The yaws and positions are S1's expressions, so they round the same way.
void placeKarts(WorldState& w, const HandlingDef& h, Site site)
{
    const float ride = rideHeight(h);
    for (int i = 0; i < kMaxKarts; ++i) {
        const auto column = static_cast<float>(i % 4);
        core::Vec3 position;
        float yaw = 0.0f;
        if (site == Site::Open) {
            position = {proving::kOpenX - 9.0f + 6.0f * column, ride, -6.0f + 12.0f * static_cast<float>(i / 4)};
            yaw = static_cast<float>(i) * 0.8f;
        } else {
            // Two rows of four across the deck, each kart turned 0.3 rad off the deck's axis, alternating.
            position = {42.0f + 9.0f * column, proving::kBridgeTop + ride, i < 4 ? -41.6f : -38.4f};
            yaw = (i % 2) != 0 ? -core::kHalfPi + 0.3f : core::kHalfPi - 0.3f;
        }
        placeKart(w.karts[static_cast<std::size_t>(i)], h, position, yaw, kKartSpeed);
    }
}

// S1's seeded draws for the bouncers, in S1's order. Each entity takes six: its position, then its velocity.
class BouncerDraws {
  public:
    explicit BouncerDraws(Site site) : site_(site) {}

    void next(core::Vec3& position, core::Vec3& velocity)
    {
        // S1 wrote each triple as one Vec3(...) constructor call, whose three arguments GCC evaluates right to left
        // (the C++ standard leaves the order open). The draws below follow that order, z first, so these are the
        // numbers S1 ran with; written as separate statements, they no longer depend on the compiler.
        const core::Vec3 centre = site_ == Site::Open ? proving::kOpenSiteCentre : proving::kDeckSiteCentre;
        const float pz = site_ == Site::Open ? -20.0f + 40.0f * draw() : -42.5f + 5.0f * draw();
        const float py = site_ == Site::Open ? 0.5f + 3.0f * draw() : 3.5f + 2.0f * draw();
        const float px = centre.x - 20.0f + 40.0f * draw();
        position = {px, py, pz};
        const float vz = -15.0f + 30.0f * draw();
        const float vy = 2.0f + 6.0f * draw();
        const float vx = -15.0f + 30.0f * draw();
        velocity = {vx, vy, vz};
    }

  private:
    // S1's LCG and its mapping to [0, 1): 24 bits, exact in a float.
    float draw()
    {
        state_ = state_ * 1664525u + 1013904223u;
        return static_cast<float>(state_ >> 8) / 16777216.0f;
    }

    Site site_;
    uint32_t state_ = 0xBADA55u;
};

// The row the mines and turrets stand in: kMineCount + kTurretCount of them, evenly from x0 to x1 inclusive.
struct Row {
    float x0, x1, z;
};
// Open: 40 m from the site's centre line (z = 0) and at least 35 m from its centre. Deck: on the ground, 20 m off
// the deck's centre line (z = -40), 17 m off its edge (z = -37) and 3 m below it.
constexpr Row kOpenRow{-160.0f, -80.0f, 40.0f};
constexpr Row kDeckRow{21.0f, 99.0f, -20.0f};
constexpr int kRowLength = kMineCount + kTurretCount;

core::Vec3 rowPosition(Site site, int indexInRow, EntityKind kind)
{
    const Row& row = site == Site::Open ? kOpenRow : kDeckRow;
    const float x = row.x0 + (row.x1 - row.x0) * static_cast<float>(indexInRow) / static_cast<float>(kRowLength - 1);
    return {x, kindDef(kind).radius, row.z};
}

EntityKind kindOfEntity(int e)
{
    return e < kBouncerCount ? EntityKind::TestBouncer
                             : (e < kBouncerCount + kMineCount ? EntityKind::TestMine : EntityKind::TestTurret);
}

// Through the store: ids, caps and order are its. The events of the setup are not wanted.
void spawnWithinCaps(WorldState& w, Site site, int count)
{
    BouncerDraws draws(site);
    EventBuffer discarded;
    for (int e = 0; e < count; ++e) {
        SpawnRequest request;
        request.kind = kindOfEntity(e);
        request.ownerSeat = static_cast<uint8_t>(e % kMaxKarts);
        if (request.kind == EntityKind::TestBouncer) {
            draws.next(request.position, request.velocity);
        } else {
            request.position = rowPosition(site, e - kBouncerCount, request.kind);
        }
        spawnEntity(w, request, discarded);
        discarded.clear();
    }
    // The caps hold by construction (8 x (4 + 3 + 1) = 64), so nothing was refused or evicted.
    assert(w.entityCount == static_cast<uint32_t>(count));
}

// S1's 64 bouncers, past the caps, so not through the store. Entity e belongs to owner e % 8 and takes slot e / 8; the
// array is in id order, which is by owner and then slot.
void writeStressBouncers(WorldState& w, Site site)
{
    BouncerDraws draws(site);
    for (int e = 0; e < kMaxEntities; ++e) {
        const auto owner = static_cast<uint8_t>(e % kMaxKarts);
        const auto slot = static_cast<uint8_t>(e / kMaxKarts);
        EntityState& entity = w.entities[static_cast<std::size_t>(owner) * kMaxKarts + slot];
        draws.next(entity.position, entity.velocity);
        entity.id = makeEntityId(owner, 0, slot).value;
        entity.spawnTick = 0;
        entity.kind = EntityKind::TestBouncer;
        entity.ownerSeat = owner;
    }
    w.entityCount = kMaxEntities;
}

} // namespace

void setupMixedScenario(WorldState& w, const HandlingDef& h, const MixedScenarioOptions& o)
{
    const core::ScopedSimFpState fpState;
    placeKarts(w, h, o.site);

    // Back to the canonical empty array: all-zero bytes, nothing live.
    w.entities.fill(EntityState{});
    w.entityCount = 0;
    if (o.bypassCaps) {
        writeStressBouncers(w, o.site);
    } else {
        spawnWithinCaps(w, o.site, std::clamp(o.entities, 0, kMaxEntities));
    }
    for (std::size_t i = 0; i < w.entityCount; ++i) {
        w.entities[i].ticksLeft = kBenchTicksLeft;
    }
}

} // namespace kr::sim
