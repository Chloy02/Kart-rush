// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M3 Task 5: the Spike Ring's handling, phase 4's touching pairs, and the rams (D8). Contact is the chassis capsules
// touching after phase 4's resolution, not the bump, which has a 15-tick cooldown. Spiked against plain is a lethal Ram
// entry on the plain kart; Spike against Spike, both ways; a bump, an amount-0 entry both ways. Shields are judged in
// applyDamage (Task 6), so a ram on a shielded kart is still collected here. The phases are called directly, as Task
// 3's tests call theirs; the whole-tick rams are Task 13's scenarios.
#include "core/FpEnv.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/Phases.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/StateCodec.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchPhases.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <span>

using namespace kr::sim;
using kr::core::Quat;
using kr::core::ScopedSimFpState;
using kr::core::Vec3;
using kr::test::KartInputs;
using kr::test::planarSpeed;
using kr::test::provingGroundsWorld;

namespace {

constexpr float kHalfPiRad = 1.57079632679f;
constexpr float kRideY = 0.6f;

// Open space: a kart goes where it is sent.
class FreeSweeper final : public ChassisSweeper {
  public:
    [[nodiscard]] SweepResult sweep(Vec3 from, Quat, Vec3 displacement) const override
    {
        SweepResult r;
        r.position = from + displacement;
        return r;
    }
};

// Phase 4 on a hand-built world, as KartContactsTest's Scene, with the touching-pairs mask asked for.
struct Scene {
    HandlingDef h;
    WorldState w = emptyWorld(1);
    std::array<KartScratch, kMaxKarts> scratch{};
    EventBuffer events;
    StepDiagnostics diag;

    void put(int seat, Vec3 pos, float yaw, Vec3 velocity = {})
    {
        KartState& k = w.karts[static_cast<size_t>(seat)];
        placeKart(k, h, pos, yaw, 0.0f);
        k.velocity = velocity;
        scratch[static_cast<size_t>(seat)].startPosition = pos;
    }

    // Starts from a mask with every bit set, so a bit the phase leaves alone shows up.
    [[nodiscard]] uint32_t run()
    {
        uint32_t mask = 0xFFFF'FFFFu;
        resolveKartContacts(h, w, scratch, FreeSweeper{}, events, diag, &mask);
        return mask;
    }

    [[nodiscard]] KartState& kart(int seat) { return w.karts[static_cast<size_t>(seat)]; }
};

// The bit of the pair i < j in M1's pair order: (0,1) is bit 0, (0,2) bit 1, ... (6,7) bit 27.
[[nodiscard]] uint32_t pairBit(int i, int j)
{
    int bit = 0;
    for (int a = 0; a < kMaxKarts; ++a) {
        for (int b = a + 1; b < kMaxKarts; ++b, ++bit) {
            if (a == i && b == j) {
                return 1u << bit;
            }
        }
    }
    return 0;
}

// A live kart in `seat` of a hand-built world; spiked as fireWeapons leaves it on a press (D5).
void putKart(WorldState& w, int seat, bool spiked)
{
    KartState& k = w.karts[static_cast<size_t>(seat)];
    placeKart(k, HandlingDef{}, {4.0f * static_cast<float>(seat), kRideY, 0.0f}, 0.0f, 0.0f);
    if (spiked) {
        k.weapon = static_cast<uint8_t>(WeaponKind::SpikeRing);
        k.ammo = 0;
        k.weaponCooldown = 200;
    }
}

[[nodiscard]] SimEvent bump(const WorldState& w, int a, int b)
{
    return SimEvent{.tick = w.tick,
                    .kind = EventKind::KartBump,
                    .seatA = static_cast<uint8_t>(a),
                    .seatB = static_cast<uint8_t>(b)};
}

[[nodiscard]] DamageList rams(const WorldState& w, uint32_t touching, std::span<const SimEvent> events = {})
{
    DamageList out;
    collectRams(w, touching, events, out);
    return out;
}

[[nodiscard]] bool hasEntry(const DamageList& d, int victim, int attacker, uint8_t amount, bool lethal)
{
    return std::any_of(d.items.begin(), d.items.begin() + d.count, [&](const DamageEntry& e) {
        return e.victim == victim && e.attacker == attacker && e.amount == amount && e.cause == DamageCause::Ram &&
               e.lethal == lethal;
    });
}

} // namespace

TEST_SUITE("sim/spike-ring") {
TEST_CASE("spikedHandling scales topSpeed, boostTopSpeed and the six steer radii of the given table, nothing else")
{
    const ScopedSimFpState fpState;
    const WeaponDef& ring = weaponDef(WeaponKind::SpikeRing);
    // Not the defaults: the result must come from the table it is given.
    HandlingDef h;
    h.topSpeed = 18.0f;
    h.boostTopSpeed = 23.0f;
    h.steerRadius = {2.0f, 3.0f, 5.0f, 7.0f, 9.0f, 11.0f};
    h.accel0 = 30.0f;
    h.chassisRadius = 0.5f;
    h.bumpCooldownTicks = 9;

    const HandlingDef s = spikedHandling(h);
    CHECK(s.topSpeed == h.topSpeed * ring.speedScale);
    CHECK(s.boostTopSpeed == h.boostTopSpeed * ring.speedScale);
    CHECK(s.topSpeed == 22.5f);
    for (size_t i = 0; i < h.steerRadius.size(); ++i) {
        CHECK(s.steerRadius[i] == h.steerRadius[i] * ring.steerScale);
    }
    CHECK(s.steerRadius[5] > 14.29f);

    HandlingDef rest = s; // every other field, byte for byte (all 4-byte fields: no padding)
    rest.topSpeed = h.topSpeed;
    rest.boostTopSpeed = h.boostTopSpeed;
    rest.steerRadius = h.steerRadius;
    CHECK(std::memcmp(&rest, &h, sizeof(HandlingDef)) == 0);
}

TEST_CASE("a spiked kart on full throttle reaches 24.5 to 25.5 m/s on the flat; a plain one stays at 20")
{
    MatchRules rules;
    rules.combat = true;
    Simulation sim(provingGroundsWorld(), HandlingDef{}, 1, rules);
    // A long clear lane of the open floor, heading +Z.
    placeKart(sim.state().karts[0], sim.handling(), {proving::kOpenX, rideHeight(sim.handling()), -220.0f}, 0.0f, 0.0f);
    KartState& k = sim.state().karts[0];
    k.weapon = static_cast<uint8_t>(WeaponKind::SpikeRing);
    k.ammo = weaponDef(WeaponKind::SpikeRing).ammo;
    EventBuffer events;
    float spikedTop = 0.0f;
    int spikedTicks = 0;
    for (int t = 0; t < 360; ++t) {
        KartInputs inputs{};
        inputs[0] = InputCmd{0, 127, t == 0 ? static_cast<uint8_t>(kFireHeld | kFirePressed) : uint8_t{0}, 0};
        events.clear();
        sim.step(inputs, events);
        if (spikeActive(k)) {
            ++spikedTicks;
            spikedTop = std::max(spikedTop, planarSpeed(k));
        }
    }
    REQUIRE(spikedTicks >= 359);
    CHECK(k.position.z > -220.0f + 100.0f); // it drove along +Z, on the floor
    CHECK(spikedTop >= 24.5f);
    CHECK(spikedTop <= 25.5f);

    // The same run without the ring: the plain top speed.
    Simulation plain(provingGroundsWorld(), HandlingDef{}, 1, rules);
    placeKart(plain.state().karts[0], plain.handling(), {proving::kOpenX, rideHeight(plain.handling()), -220.0f}, 0.0f,
              0.0f);
    float plainTop = 0.0f;
    for (int t = 0; t < 360; ++t) {
        KartInputs inputs{};
        inputs[0] = InputCmd{0, 127, 0, 0};
        events.clear();
        plain.step(inputs, events);
        plainTop = std::max(plainTop, planarSpeed(plain.state().karts[0]));
    }
    CHECK(plainTop <= 20.5f);
}

TEST_CASE("touching pairs: two karts driven into each other set their bit on every touching tick, bump cooldown or not")
{
    const ScopedSimFpState fpState;
    Scene s;
    // Nose to nose on the X axis, 0.4 m of overlap, each driven at the other at 5 m/s.
    s.put(0, {-0.8f, kRideY, 0}, kHalfPiRad, {5.0f, 0, 0});
    s.put(1, {0.8f, kRideY, 0}, -kHalfPiRad, {-5.0f, 0, 0});
    int bumps = 0;
    int touchingWithoutBump = 0;
    for (int t = 0; t < 40; ++t) {
        s.events.clear();
        const uint32_t mask = s.run();
        CHECK_MESSAGE(mask == pairBit(0, 1), "tick " << t);
        bumps += static_cast<int>(s.events.count);
        touchingWithoutBump += s.events.count == 0 ? 1 : 0;
        // The drive keeps pushing them together: the next tick starts where this one ended, closing at 10 m/s again.
        for (int seat = 0; seat < 2; ++seat) {
            KartState& k = s.kart(seat);
            s.scratch[static_cast<size_t>(seat)].startPosition = k.position;
            k.velocity = {seat == 0 ? 5.0f : -5.0f, 0, 0};
            k.position += k.velocity * kDt;
        }
        // The step's timers.
        for (auto& row : s.w.pairCooldown) {
            for (uint8_t& c : row) {
                c = c > 0 ? static_cast<uint8_t>(c - 1) : uint8_t{0};
            }
        }
    }
    CHECK(bumps == 3); // ticks 0, 15 and 30: the cooldown limits the bumps, not the contact
    CHECK(touchingWithoutBump == 37);
}

TEST_CASE("touching pairs: each pair's bit in M1's pair order, (0,1) bit 0 to (6,7) bit 27")
{
    const ScopedSimFpState fpState;
    CHECK(pairBit(0, 1) == 1u << 0);
    CHECK(pairBit(1, 2) == 1u << 7);
    CHECK(pairBit(2, 5) == 1u << 15);
    CHECK(pairBit(6, 7) == 1u << 27);
    Scene s;
    // Two touching pairs, each 0.9 m between parallel axes (the radii's sum), far from each other; seat 3 alone.
    s.put(2, {0.0f, kRideY, 0.0f}, 0.0f);
    s.put(5, {0.9f, kRideY, 0.0f}, 0.0f);
    s.put(6, {20.0f, kRideY, 0.0f}, 0.0f);
    s.put(7, {20.9f, kRideY, 0.0f}, 0.0f);
    s.put(3, {40.0f, kRideY, 0.0f}, 0.0f);
    CHECK(s.run() == (pairBit(2, 5) | pairBit(6, 7)));
}

TEST_CASE("touching pairs: within 1 mm the bit is set; 2 mm or 1 m apart, or with a kart not live, it is clear")
{
    const ScopedSimFpState fpState;
    const auto maskAtGap = [](float gap) {
        Scene s;
        s.put(0, {0.0f, kRideY, 0.0f}, 0.0f);
        s.put(1, {2.0f * s.h.chassisRadius + gap, kRideY, 0.0f}, 0.0f);
        return s.run();
    };
    CHECK(maskAtGap(0.0005f) == pairBit(0, 1)); // apart, so no overlap at all, but within 1 mm
    CHECK(maskAtGap(-0.001f) == pairBit(0, 1)); // overlapping inside the slop, left as it is
    CHECK(maskAtGap(0.002f) == 0u);
    CHECK(maskAtGap(1.0f) == 0u);

    Scene s; // overlapping, but one is a wreck: no contact
    s.put(0, {0.0f, kRideY, 0.0f}, 0.0f);
    s.put(1, {0.5f, kRideY, 0.0f}, 0.0f);
    s.kart(1).life = LifeState::Wrecked;
    CHECK(s.run() == 0u);
}

TEST_CASE("touching pairs: asking for the mask changes nothing else the phase does (combat off stays M1's)")
{
    const ScopedSimFpState fpState;
    Scene with;
    Scene without;
    for (Scene* s : {&with, &without}) {
        s->put(0, {-0.8f, kRideY, 0}, kHalfPiRad, {5.0f, 0, 0});
        s->put(1, {0.8f, kRideY, 0}, -kHalfPiRad, {-5.0f, 0, 0});
        s->put(4, {10.0f, kRideY, 0}, 0.3f, {0, 0, 2.0f});
        s->put(5, {10.5f, kRideY, 0.4f}, 1.1f, {-1.0f, 0, 0});
    }
    CHECK(with.run() == (pairBit(0, 1) | pairBit(4, 5)));
    resolveKartContacts(without.h, without.w, without.scratch, FreeSweeper{}, without.events, without.diag);
    CHECK(hashWorld(with.w) == hashWorld(without.w));
    REQUIRE(with.events.count == without.events.count);
    CHECK(with.events.count >= 1); // the head-on pair bumps
    for (uint32_t i = 0; i < with.events.count; ++i) {
        CHECK(with.events.items[i] == without.events.items[i]);
    }
    CHECK(with.diag.kartContacts == without.diag.kartContacts);
    CHECK(with.diag.bumps == without.diag.bumps);
    CHECK(with.diag.tunnelFixes == without.diag.tunnelFixes);
    CHECK(with.diag.maxPairPenetrationAfter == without.diag.maxPairPenetrationAfter);
}

TEST_CASE("collectRams: spiked against plain is one lethal Ram entry on the plain kart, whichever seat is spiked")
{
    const ScopedSimFpState fpState;
    WorldState w = emptyWorld(1);
    putKart(w, 2, true);
    putKart(w, 5, false);
    putKart(w, 6, false);
    putKart(w, 7, true);
    DamageList d = rams(w, pairBit(2, 5) | pairBit(6, 7));
    CHECK(d.count == 2);
    CHECK(hasEntry(d, 5, 2, kMaxHealth, true));
    CHECK(hasEntry(d, 6, 7, kMaxHealth, true));

    // Touching alone is no attack: two plain karts, or a pair whose bit is clear, give nothing.
    CHECK(rams(w, pairBit(5, 6)).count == 0);
    CHECK(rams(w, 0).count == 0);
    // A Spike Ring held but not pressed (ammo 1), or one whose time has run out (cooldown 0), is not spiked.
    w.karts[2].ammo = 1;
    w.karts[7].weaponCooldown = 0;
    CHECK(rams(w, pairBit(2, 5) | pairBit(6, 7)).count == 0);
}

TEST_CASE("collectRams: Spike against Spike is lethal both ways")
{
    const ScopedSimFpState fpState;
    WorldState w = emptyWorld(1);
    putKart(w, 1, true);
    putKart(w, 4, true);
    const DamageList d = rams(w, pairBit(1, 4));
    CHECK(d.count == 2);
    CHECK(hasEntry(d, 1, 4, kMaxHealth, true));
    CHECK(hasEntry(d, 4, 1, kMaxHealth, true));
}

TEST_CASE("collectRams: this tick's bump is an amount-0 attack both ways, so it names the last attacker")
{
    const ScopedSimFpState fpState;
    WorldState w = emptyWorld(1);
    w.tick = 77;
    putKart(w, 2, false);
    putKart(w, 5, false);
    const std::array<SimEvent, 1> events{bump(w, 2, 5)};
    const DamageList d = rams(w, pairBit(2, 5), events);
    CHECK(d.count == 2);
    CHECK(hasEntry(d, 2, 5, 0, false));
    CHECK(hasEntry(d, 5, 2, 0, false));

    // Other events of the tick are not bumps.
    SimEvent other = bump(w, 2, 5);
    other.kind = EventKind::EntityHitKart;
    CHECK(rams(w, pairBit(2, 5), std::span<const SimEvent>(&other, 1)).count == 0);
}

TEST_CASE("collectRams: a ram on a shielded kart is still collected; the shield is applyDamage's to judge (Task 6)")
{
    const ScopedSimFpState fpState;
    WorldState w = emptyWorld(1);
    putKart(w, 0, true);
    putKart(w, 3, false);
    w.karts[3].invulnTicks = 120;
    const DamageList d = rams(w, pairBit(0, 3));
    CHECK(d.count == 1);
    CHECK(hasEntry(d, 3, 0, kMaxHealth, true));
}
} // TEST_SUITE("sim/spike-ring")
