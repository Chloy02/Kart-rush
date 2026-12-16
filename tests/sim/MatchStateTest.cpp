// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M3 Task 1: the match block inside WorldState (D2), the combat rules as data, and the switch (D1). With combat off the
// step is M1's, byte for byte, and the block stays zero; with it on, the combat tick runs, fireWeapons keeps every
// weapon's books (I2), and the clean-up of review minor 1 runs on every tick, after the end too. The other phases are
// wave A's stubs here, so these cases read state only.
#include "sim/match/MatchState.hpp"

#include "core/FpEnv.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "sim/Events.hpp"
#include "sim/Phases.hpp"
#include "sim/SimHarness.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/StateCodec.hpp"
#include "sim/Step.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/tools/MixedScenario.hpp"
#include "sim/tools/ScriptedDriver.hpp"
#include "sim/world/EntityState.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <initializer_list>
#include <memory>
#include <span>
#include <vector>

using namespace kr::sim;
using kr::core::Vec3;
using kr::test::KartInputs;
using kr::test::planarSpeed;
using kr::test::provingGroundsWorld;

namespace {

constexpr uint64_t kSeed = 1;
// The bytes before the block: M1's whole world (D2).
constexpr std::size_t kPrefixBytes = 3448;

// The mixed scenario's length here; the sanitizers run a shorter one, as DeterminismTest does.
#ifdef KR_SANITIZE
constexpr int kMixedTicks = 120;
#else
constexpr int kMixedTicks = 600;
#endif

constexpr InputCmd kPress{0, 0, kFireHeld | kFirePressed, 0};
constexpr InputCmd kRelease{0, 0, kFireReleased, 1};
constexpr InputCmd kFullThrottle{0, 127, 0, 0};

[[nodiscard]] MatchRules combatRules()
{
    MatchRules rules;
    rules.combat = true;
    return rules;
}

[[nodiscard]] bool allZero(std::span<const uint8_t> bytes)
{
    return std::all_of(bytes.begin(), bytes.end(), [](uint8_t b) { return b == 0; });
}

// One kart, seat 0, at rest on the open floor, in a simulation that runs `rules`.
struct Rig {
    explicit Rig(const MatchRules& r) : sim(provingGroundsWorld(), HandlingDef{}, kSeed, r)
    {
        placeKart(sim.state().karts[0], sim.handling(), {proving::kOpenX, rideHeight(sim.handling()), 0.0f}, 0.0f,
                  0.0f);
    }
    KartState& kart() { return sim.state().karts[0]; }
    void step(InputCmd c = {})
    {
        KartInputs inputs{};
        inputs[0] = c;
        events.clear();
        sim.step(inputs, events);
    }
    void give(WeaponKind kind)
    {
        kart().weapon = static_cast<uint8_t>(kind);
        kart().ammo = weaponDef(kind).ammo;
        kart().weaponCooldown = 0;
    }

    Simulation sim;
    EventBuffer events;
};

struct WeaponAfter {
    uint8_t weapon = 0, ammo = 0;
    uint16_t cooldown = 0;
    bool spiked = false;
};

// Steps the rig's ticks 0 to ticks - 1, pressing fire on the ticks in `presses` and releasing it on the tick after
// (neutral input otherwise), and gives seat 0's weapon state after each tick.
[[nodiscard]] std::vector<WeaponAfter> run(Rig& rig, int ticks, std::initializer_list<int> presses)
{
    std::vector<WeaponAfter> after;
    for (int t = 0; t < ticks; ++t) {
        const bool press = std::find(presses.begin(), presses.end(), t) != presses.end();
        const bool release = std::find(presses.begin(), presses.end(), t - 1) != presses.end();
        rig.step(press ? kPress : release ? kRelease : InputCmd{});
        const KartState& k = rig.kart();
        after.push_back({k.weapon, k.ammo, k.weaponCooldown, spikeActive(k)});
    }
    return after;
}

} // namespace

TEST_SUITE("sim/match-state") {
TEST_CASE("the match block: 96 bytes after the cooldowns, a 3,544-byte world, all-zero in an empty world (D2)")
{
    CHECK(sizeof(MatchState) == 96);
    CHECK(sizeof(WorldState) == 3544);
    CHECK(kSerializedWorldBytes == 3544);
    const WorldState w = emptyWorld(7);
    CHECK(w.match == MatchState{});
    std::array<uint8_t, kSerializedWorldBytes> bytes{};
    bytes.fill(0xAA);
    REQUIRE(serializeWorld(w, bytes) == kSerializedWorldBytes);
    CHECK(allZero(std::span{bytes}.subspan(kPrefixBytes)));
}

TEST_CASE("serializeWorld writes the block at bytes [3448, 3544), field by field, little-endian, after M1's world")
{
    WorldState w = emptyWorld(kSeed);
    placeKart(w.karts[2], HandlingDef{}, {1.0f, 2.0f, 3.0f}, 0.5f, 4.0f);
    std::array<uint8_t, kSerializedWorldBytes> before{};
    REQUIRE(serializeWorld(w, before) == kSerializedWorldBytes);

    w.match.seats[0] = {1, 2, 3, 4};
    w.match.seats[7] = {0x71, 0x72, 0x73, 0x74};
    w.match.lootReadyTick[0] = 0x01020304u;
    w.match.lootReadyTick[15] = 0xA1B2C3D4u;
    std::array<uint8_t, kSerializedWorldBytes> b{};
    REQUIRE(serializeWorld(w, b) == kSerializedWorldBytes);
    // M1's 3,448 bytes are untouched by the block.
    CHECK(std::equal(b.begin(), b.begin() + kPrefixBytes, before.begin()));
    const auto at = [&b](std::size_t offset, std::initializer_list<uint8_t> expected) {
        std::size_t i = offset;
        for (const uint8_t byte : expected) {
            INFO("offset " << i);
            CHECK(b[i] == byte);
            ++i;
        }
    };
    at(3448, {1, 2, 3, 4});                      // seat 0: score, deaths, respawnPoint, reserved
    at(3448 + 7 * 4, {0x71, 0x72, 0x73, 0x74});  // seat 7
    at(3480, {0x04, 0x03, 0x02, 0x01});          // lootReadyTick[0]
    at(3480 + 15 * 4, {0xD4, 0xC3, 0xB2, 0xA1}); // lootReadyTick[15], the last four bytes
    CHECK(allZero(std::span{b}.subspan(3448 + 8, 20)));
    CHECK(allZero(std::span{b}.subspan(3484, 56)));
}

TEST_CASE("the new entity kinds: Rocket 5 and Mine 6, as the Contracts table defines them")
{
    CHECK(static_cast<int>(EntityKind::Rocket) == 5);
    CHECK(static_cast<int>(EntityKind::Mine) == 6);
    const EntityKindDef& rocket = kindDef(EntityKind::Rocket);
    CHECK(rocket.cls == EntityClass::Projectile);
    CHECK(rocket.radius == 0.25f);
    CHECK(rocket.gravityScale == 0.0f);
    CHECK(rocket.lifetimeTicks == 186); // 6 arming + 180 flying
    CHECK_FALSE(rocket.bouncesOffArena);
    CHECK(rocket.harmlessToOwner);
    const EntityKindDef& mine = kindDef(EntityKind::Mine);
    CHECK(mine.cls == EntityClass::Trap);
    CHECK(mine.radius == 0.40f);
    CHECK(mine.gravityScale == 1.0f);
    CHECK(mine.lifetimeTicks == 1800);
    CHECK_FALSE(mine.bouncesOffArena);
    CHECK(mine.harmlessToOwner);
    // past the table (M6: 7-9 are Shell, FrostShot, Sentry): all-zero
    CHECK(kindDef(static_cast<EntityKind>(10)).lifetimeTicks == 0);
    CHECK(kEntityArming == 1);
    CHECK(kEntityResting == 2);
    CHECK(static_cast<int>(EventKind::KartWrecked) == 6);
    CHECK(static_cast<int>(EventKind::LootPicked) == 7);
    CHECK(static_cast<int>(DamageCause::Stinger) == 1);
    CHECK(static_cast<int>(DamageCause::Void) == 5);
}

TEST_CASE("weaponDef gives each row of the Contracts table; None and an unknown value are all zero")
{
    const WeaponDef& stinger = weaponDef(WeaponKind::Stinger);
    CHECK(stinger.ammo == 120);
    CHECK(stinger.cooldownTicks == 3);
    CHECK(stinger.damage == 1);
    CHECK(stinger.range == 30.0f);
    CHECK(stinger.fullDamageRange == 10.0f);
    CHECK(stinger.coneCos == 0.81915204f);
    CHECK(stinger.falloffEnd256 == 128);
    CHECK(stinger.windupTicks == 0);
    CHECK(stinger.speed == 0.0f);
    CHECK(stinger.splashDamage == 0);
    CHECK(stinger.dropBehind == 0.0f);
    CHECK(stinger.speedScale == 0.0f);

    const WeaponDef& rockets = weaponDef(WeaponKind::TriRockets);
    CHECK(rockets.ammo == 3);
    CHECK(rockets.cooldownTicks == 15);
    CHECK(rockets.windupTicks == 6);
    CHECK(rockets.flightTicks == 180);
    CHECK(rockets.speed == 35.0f);
    CHECK(rockets.damage == 45);
    CHECK(rockets.splashDamage == 20);
    CHECK(rockets.splashRadius == 2.5f);
    CHECK(rockets.range == 0.0f);
    CHECK(rockets.coneCos == 0.0f);

    const WeaponDef& mines = weaponDef(WeaponKind::PocketMines);
    CHECK(mines.ammo == 3);
    CHECK(mines.cooldownTicks == 15);
    CHECK(mines.damage == 100);
    CHECK(mines.splashDamage == 0);
    CHECK(mines.dropBehind == 1.6f);
    CHECK(mines.speed == 0.0f);

    const WeaponDef& spike = weaponDef(WeaponKind::SpikeRing);
    CHECK(spike.ammo == 1);
    CHECK(spike.cooldownTicks == 360);
    CHECK(spike.speedScale == 1.25f);
    CHECK(spike.steerScale == 1.3f);
    CHECK(spike.damage == 0);

    for (const WeaponKind none : {WeaponKind::None, static_cast<WeaponKind>(9), static_cast<WeaponKind>(255)}) {
        const WeaponDef& d = weaponDef(none);
        CHECK(d.ammo == 0);
        CHECK(d.cooldownTicks == 0);
        CHECK(d.damage == 0);
        CHECK(d.speed == 0.0f);
        CHECK(d.steerScale == 0.0f);
    }
    // The rules' loot weights are indexed by WeaponKind (D11).
    const MatchRules rules;
    CHECK(rules.lootWeights == std::array<uint8_t, kWeaponKinds>{0, 25, 35, 25, 15});
    CHECK_FALSE(rules.combat);
    CHECK(rules.matchTicks == 10800);
    CHECK(rules.respawnTicks == 180);
    CHECK(rules.shieldTicks == 120);
    CHECK(rules.attackCreditTicks == 180);
    CHECK(rules.lootRespawnTicks == 360);
    CHECK(rules.lootPickupRadius == 1.8f);
}

TEST_CASE("truth tables: spikeActive, stingerFiring, lootReady and matchOver; muzzle is 1.5 m along the forward")
{
    WorldState w = emptyWorld(kSeed);
    KartState& k = w.karts[0];
    placeKart(k, HandlingDef{}, {10.0f, 0.6f, -4.0f}, 0.8f, 0.0f);
    const auto set = [&k](WeaponKind kind, uint8_t ammo, uint16_t cooldown) {
        k.weapon = static_cast<uint8_t>(kind);
        k.ammo = ammo;
        k.weaponCooldown = cooldown;
    };
    set(WeaponKind::SpikeRing, 0, 360);
    CHECK(spikeActive(k));
    set(WeaponKind::SpikeRing, 0, 1);
    CHECK(spikeActive(k));
    set(WeaponKind::SpikeRing, 0, 0); // spent
    CHECK_FALSE(spikeActive(k));
    set(WeaponKind::SpikeRing, 1, 0); // held, not pressed
    CHECK_FALSE(spikeActive(k));
    set(WeaponKind::TriRockets, 0, 5);
    CHECK_FALSE(spikeActive(k));

    set(WeaponKind::Stinger, 120, 0); // a full magazine: not started
    CHECK_FALSE(stingerFiring(k));
    set(WeaponKind::Stinger, 119, 3);
    CHECK(stingerFiring(k));
    set(WeaponKind::Stinger, 1, 0);
    CHECK(stingerFiring(k));
    set(WeaponKind::Stinger, 0, 3); // spent
    CHECK_FALSE(stingerFiring(k));
    set(WeaponKind::TriRockets, 2, 0);
    CHECK_FALSE(stingerFiring(k));

    MatchState m{};
    CHECK(lootReady(m, 3, 0));
    CHECK(lootReady(m, 3, 5000));
    m.lootReadyTick[3] = 100;
    CHECK_FALSE(lootReady(m, 3, 99));
    CHECK(lootReady(m, 3, 100));
    CHECK(lootReady(m, 3, 101));
    CHECK(lootReady(m, 4, 99));

    MatchRules rules;
    rules.matchTicks = 50;
    w.tick = 50;
    CHECK_FALSE(matchOver(w, rules)); // combat off: never over
    rules.combat = true;
    CHECK(matchOver(w, rules));
    w.tick = 49;
    CHECK_FALSE(matchOver(w, rules));

    const Vec3 forward = kr::core::rotate(k.orientation, Vec3{0.0f, 0.0f, 1.0f});
    const Vec3 offset = muzzle(k) - k.position;
    CHECK(offset.x == doctest::Approx(1.5f * forward.x).epsilon(1e-6));
    CHECK(offset.y == doctest::Approx(1.5f * forward.y).epsilon(1e-6));
    CHECK(offset.z == doctest::Approx(1.5f * forward.z).epsilon(1e-6));
    CHECK(std::sqrt(offset.x * offset.x + offset.y * offset.y + offset.z * offset.z) == doctest::Approx(1.5f));
}

TEST_CASE("combat off: MatchRules{} is no rules at all, M1 byte for byte, TestRockets and all; the block stays zero")
{
    const std::shared_ptr<const PhysicsWorld> world = provingGroundsWorld();
    const HandlingDef h;
    const std::unique_ptr<ChassisSweeper> sweeper = makeArenaSweeper(*world, h);
    WorldState none = emptyWorld(kSeed);
    MixedScenarioOptions options;
    options.site = Site::Open;
    options.entities = 20;
    setupMixedScenario(none, h, options);
    WorldState off = none;
    const MatchRules offRules;
    std::vector<ScriptedDriver> drivers;
    for (uint8_t seat = 0; seat < kMaxKarts; ++seat) {
        drivers.push_back(mixedDriverFor(seat, Site::Open, 30));
    }
    bool sameEveryTick = true, blockZero = true;
    int spawned = 0;
    EventBuffer noneEvents, offEvents;
    for (int t = 0; t < kMixedTicks; ++t) {
        KartInputs inputs{};
        for (uint8_t seat = 0; seat < kMaxKarts; ++seat) {
            inputs[seat] = drivers[seat].think(none, seat, none.tick);
        }
        noneEvents.clear();
        offEvents.clear();
        stepWorld(StepContext{*world, h, *sweeper}, none, inputs, noneEvents);
        stepWorld(StepContext{*world, h, *sweeper, &offRules}, off, inputs, offEvents);
        sameEveryTick = sameEveryTick && hashWorld(none) == hashWorld(off) &&
                        std::ranges::equal(noneEvents.view(), offEvents.view());
        blockZero = blockZero && off.match == MatchState{} && none.match == MatchState{};
        for (const SimEvent& e : offEvents.view()) {
            spawned += e.kind == EventKind::EntitySpawned ? 1 : 0;
        }
    }
    CHECK(sameEveryTick);
    CHECK(blockZero);
    CHECK(spawned > 0); // the fire taps launched M1's TestRockets
}

TEST_CASE("combat on: the mixed scenario runs with no assert, and a fire tap never launches a TestRocket")
{
    Simulation sim(provingGroundsWorld(), HandlingDef{}, kSeed, combatRules());
    kr::test::setUpMixedScenario(sim, Site::Open);
    REQUIRE(sim.rules().combat);
    std::vector<ScriptedDriver> drivers;
    for (uint8_t seat = 0; seat < kMaxKarts; ++seat) {
        drivers.push_back(mixedDriverFor(seat, Site::Open, 30));
    }
    std::array<Vec3, kMaxKarts> start{};
    for (std::size_t seat = 0; seat < kMaxKarts; ++seat) {
        start[seat] = sim.state().karts[seat].position;
    }
    EventBuffer events;
    bool testRocket = false;
    for (int t = 0; t < kMixedTicks; ++t) {
        KartInputs inputs{};
        for (uint8_t seat = 0; seat < kMaxKarts; ++seat) {
            inputs[seat] = drivers[seat].think(sim.state(), seat, sim.state().tick);
        }
        events.clear();
        sim.advance(inputs, events);
        for (uint32_t i = 0; i < sim.state().entityCount; ++i) {
            testRocket = testRocket || sim.state().entities[i].kind == EntityKind::TestRocket;
        }
    }
    CHECK(sim.state().tick == static_cast<Tick>(kMixedTicks));
    // A fire press is a weapon's (none, until a box is taken), never M1's test launcher. Stays true with wave A.
    CHECK_FALSE(testRocket);
    float farthest = 0.0f;
    for (std::size_t seat = 0; seat < kMaxKarts; ++seat) {
        const Vec3 moved = sim.state().karts[seat].position - start[seat];
        farthest = std::max(farthest, moved.x * moved.x + moved.z * moved.z);
    }
    CHECK(farthest > 1.0f); // the karts were driven
}

TEST_CASE("combat on: a fire press without a weapon spawns nothing; the same press with combat off spawns a TestRocket")
{
    Rig combat(combatRules());
    combat.step(kPress);
    CHECK(combat.sim.state().entityCount == 0);
    CHECK(combat.events.count == 0);

    Rig off{MatchRules{}};
    off.step(kPress);
    CHECK(off.sim.state().entityCount == 1);
    REQUIRE(off.events.count > 0);
    CHECK(off.sim.state().entities[0].kind == EntityKind::TestRocket);
}

TEST_CASE("combat on: at matchTicks a kart on full throttle stops being driven; its speed only falls from then (D3)")
{
    MatchRules rules = combatRules();
    rules.matchTicks = 90;
    Rig rig(rules);
    for (int t = 0; t < 90; ++t) {
        rig.step(kFullThrottle);
    }
    const float atEnd = planarSpeed(rig.kart());
    REQUIRE(atEnd > 5.0f);
    float previous = atEnd;
    bool onlyFalls = true;
    for (int t = 0; t < 120; ++t) {
        rig.step(kFullThrottle); // ignored: every input is neutral once the match is over
        const float speed = planarSpeed(rig.kart());
        onlyFalls = onlyFalls && speed <= previous;
        previous = speed;
    }
    CHECK(onlyFalls);
    CHECK(previous < atEnd);
}

TEST_CASE("weapon bookkeeping: Tri-Rockets and Pocket Mines spend one per press, 15 ticks apart, then clear (I2)")
{
    for (const WeaponKind kind : {WeaponKind::TriRockets, WeaponKind::PocketMines}) {
        INFO("weapon " << static_cast<int>(kind));
        Rig rig(combatRules());
        rig.give(kind);
        const auto held = static_cast<uint8_t>(kind);
        const std::vector<WeaponAfter> after = run(rig, 60, {0, 5, 15, 30});
        // The press sets the cooldown to 15, and the same tick's timers count it once.
        CHECK(after[0].ammo == 2);
        CHECK(after[0].cooldown == 14);
        // A press during the cooldown changes nothing but the count.
        CHECK(after[5].ammo == 2);
        CHECK(after[5].cooldown == after[4].cooldown - 1);
        CHECK(after[14].ammo == 2);
        CHECK(after[14].cooldown == 0);
        CHECK(after[15].ammo == 1);
        CHECK(after[29].ammo == 1);
        CHECK(after[30].ammo == 0);
        // Spent: held until the cooldown is out, then cleared, 15 ticks after the third press.
        CHECK(after[44].weapon == held);
        CHECK(after[44].ammo == 0);
        CHECK(after[45].weapon == 0);
        CHECK(after[59].weapon == 0);
    }
}

TEST_CASE("weapon bookkeeping: the Stinger fires a round on the press, then every 3 ticks, unstoppable, then clears")
{
    Rig rig(combatRules());
    rig.give(WeaponKind::Stinger);
    // A second press while it fires changes nothing; after the first tick the input is neutral.
    const std::vector<WeaponAfter> after = run(rig, 365, {0, 100});
    for (int t = 0; t <= 357; ++t) {
        INFO("after tick " << t);
        CHECK(after[static_cast<std::size_t>(t)].weapon == static_cast<uint8_t>(WeaponKind::Stinger));
        CHECK(after[static_cast<std::size_t>(t)].ammo == 120 - (t / 3 + 1));
    }
    CHECK(after[359].weapon == static_cast<uint8_t>(WeaponKind::Stinger)); // spent, the last cooldown running
    CHECK(after[359].ammo == 0);
    CHECK(after[360].weapon == 0); // cleared 3 ticks after the last round
}

TEST_CASE("weapon bookkeeping: the Spike Ring's press gives ammo 0 and cooldown 360; active for 360 ticks; then clears")
{
    Rig rig(combatRules());
    rig.give(WeaponKind::SpikeRing);
    const std::vector<WeaponAfter> after = run(rig, 365, {0});
    CHECK(after[0].ammo == 0);
    CHECK(after[0].cooldown == 359); // 360, counted once by the press tick's own timers
    // On from the press tick (0) through tick 359: the states after ticks 0 to 358, and the press tick itself.
    int activeStates = 0;
    for (const WeaponAfter& a : after) {
        activeStates += a.spiked ? 1 : 0;
    }
    CHECK(activeStates == 359);
    CHECK(after[358].spiked);
    CHECK_FALSE(after[359].spiked);
    CHECK(after[359].weapon == static_cast<uint8_t>(WeaponKind::SpikeRing));
    CHECK(after[360].weapon == 0);
}

TEST_CASE("weapon bookkeeping: a wrecked kart's weapon state never changes, and nothing fires after the end")
{
    for (const WeaponKind kind :
         {WeaponKind::Stinger, WeaponKind::TriRockets, WeaponKind::PocketMines, WeaponKind::SpikeRing}) {
        INFO("weapon " << static_cast<int>(kind));
        Rig wrecked(combatRules());
        wrecked.give(kind);
        wrecked.kart().ammo = 1; // mid-magazine: a Stinger with 1 round left would fire whatever the input
        wrecked.kart().weaponCooldown = 2;
        wrecked.kart().life = LifeState::Wrecked;
        wrecked.kart().respawnTicks = 1000; // stays wrecked throughout, whatever stepMatchFlow does (Task 6)
        const KartState before = wrecked.kart();
        const std::vector<WeaponAfter> after = run(wrecked, 10, {0, 3, 6});
        CHECK(after.back().weapon == before.weapon);
        CHECK(after.back().ammo == before.ammo);
        CHECK(after.back().cooldown == before.weaponCooldown);

        MatchRules rules = combatRules();
        rules.matchTicks = 5;
        Rig over(rules);
        for (int t = 0; t < 5; ++t) {
            over.step();
        }
        over.give(kind);
        const uint8_t full = over.kart().ammo;
        const std::vector<WeaponAfter> pressed = run(over, 10, {0, 3, 6});
        CHECK(pressed.back().ammo == full);
        CHECK_FALSE(pressed.back().spiked);
    }
    // A spent weapon on a wrecked kart is not cleared either.
    Rig spent(combatRules());
    spent.give(WeaponKind::TriRockets);
    spent.kart().ammo = 0;
    spent.kart().life = LifeState::Wrecked;
    spent.kart().respawnTicks = 1000;
    spent.step();
    CHECK(spent.kart().weapon == static_cast<uint8_t>(WeaponKind::TriRockets));
}

TEST_CASE("clean-up (review minor 1), before and after the end: an attack 181 ticks old is cleared, a ready box is 0")
{
    for (const uint32_t matchTicks : {10800u, 500u}) {
        INFO("matchTicks " << matchTicks);
        MatchRules rules = combatRules();
        rules.matchTicks = matchTicks;
        Rig rig(rules);
        // 3 m from kart 0 and from every loot point: no bump and no pickup once wave A is in (Tasks 5 to 7).
        placeKart(rig.sim.state().karts[1], rig.sim.handling(), {proving::kOpenX + 3.0f, 0.6f, 0.0f}, 0.0f, 0.0f);
        WorldState& w = rig.sim.state();
        w.tick = 1000;
        w.karts[0].lastAttacker = 3;
        w.karts[0].lastAttackTick = 1000 - 181;
        w.karts[1].lastAttacker = 2;
        w.karts[1].lastAttackTick = 1000 - 180;
        w.match.lootReadyTick[2] = 1000;
        w.match.lootReadyTick[3] = 1001;
        w.match.lootReadyTick[4] = 1500;

        rig.step();
        CHECK(w.karts[0].lastAttacker == -1);
        CHECK(w.karts[0].lastAttackTick == 0);
        CHECK(w.karts[1].lastAttacker == 2); // 180 ticks old: still credited
        CHECK(w.karts[1].lastAttackTick == 1000 - 180);
        CHECK(w.match.lootReadyTick[2] == 0);
        CHECK(w.match.lootReadyTick[3] == 1001); // never earlier than the state's own tick
        CHECK(w.match.lootReadyTick[4] == 1500);

        rig.step();
        CHECK(w.karts[1].lastAttacker == -1);
        CHECK(w.karts[1].lastAttackTick == 0);
        CHECK(w.match.lootReadyTick[3] == 0);
        CHECK(w.match.lootReadyTick[4] == 1500);
    }
}

TEST_CASE("Proving Grounds' 12 loot points: on the floor, 3 m clear of every spawn, at least 4 in the herded open site")
{
    const ArenaDef arena = provingGrounds();
    REQUIRE(arena.lootPoints.size() == 12);
    const std::shared_ptr<const PhysicsWorld> world = provingGroundsWorld();
    REQUIRE(world->lootPoints().size() == arena.lootPoints.size());
    const kr::core::ScopedSimFpState fpState;
    int inOpenSite = 0;
    for (std::size_t i = 0; i < arena.lootPoints.size(); ++i) {
        INFO("loot point " << i);
        const Vec3 p = arena.lootPoints[i];
        CHECK(world->lootPoints()[i].x == p.x);
        CHECK(world->lootPoints()[i].y == p.y);
        CHECK(world->lootPoints()[i].z == p.z);
        HitList probe;
        world->castWheelProbe(p + Vec3{0.0f, 2.0f, 0.0f}, Vec3{0.0f, -4.0f, 0.0f}, probe);
        REQUIRE(probe.count > 0);
        const float above = p.y - probe.hits[0].point.y;
        CHECK(above >= 0.0f);
        CHECK(above <= 0.1f);
        CHECK(probe.hits[0].normal.y > 0.999f); // flat floor
        for (const SpawnPoint& s : arena.spawns) {
            const float dx = p.x - s.ground.x, dz = p.z - s.ground.z;
            CHECK(std::sqrt(dx * dx + dz * dz) >= 3.0f);
        }
        // ScriptedDriver's Site::Open herds within 14 m of the open site's centre.
        const float ox = p.x - proving::kOpenSiteCentre.x, oz = p.z - proving::kOpenSiteCentre.z;
        inOpenSite += std::sqrt(ox * ox + oz * oz) < 14.0f ? 1 : 0;
    }
    CHECK(inOpenSite >= 4);
}
} // TEST_SUITE("sim/match-state")
