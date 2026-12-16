// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M3's combat gate (Task 13): first B1 end to end, a server tick whose events include a KartWrecked and a LootPicked
// reaching every client; then whole combat matches on the loopback, at 150 +- 20 ms with 2% loss, held to the events'
// and the standings' agreement and to the budgets. M6 Task 15 adds the v1 gate: all 8 weapons from the boxes
// (v1MatchRules) over protocol 4.
#include "core/Vec3.hpp"
#include "net/client/EventLedger.hpp"
#include "net/server/MatchServer.hpp"
#include "net/tools/MatchAudit.hpp"
#include "net/tools/MatchHarness.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/match/MatchState.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/EntityState.hpp"
#include "sim/world/ProvingGrounds.hpp"
#include "support/MatchServerTestSupport.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <doctest/doctest.h>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace kr::net;
using kr::sim::EventKind;
using kr::sim::SimEvent;
using kr::sim::Tick;

namespace {

#ifdef KR_SANITIZE
constexpr bool kSanitized = true;
#else
constexpr bool kSanitized = false;
#endif

// I6: 8 clients, a 45 s match inside 60 s of virtual time. Under KR_SANITIZE (a Debug build, Jolt included) two clients
// and six server seats, so that eight armed karts still fight, in a 15 s match inside 20 s: the gates are the same.
struct CombatRun {
    int clients, serverSeats;
    double seconds, matchSeconds;
};
constexpr CombatRun kGateRun = kSanitized ? CombatRun{2, 6, 20.0, 15.0} : CombatRun{8, 0, 60.0, 45.0};

[[nodiscard]] SimEvent wreckEvent(Tick tick, uint8_t victim, uint8_t credited, kr::sim::DamageCause cause)
{
    return {tick, EventKind::KartWrecked, victim, credited, static_cast<uint8_t>(cause), 0};
}

// The entity kind each weapon makes (M3 D6, M6 D12-D15), by WeaponKind; None for one that makes none.
constexpr std::array<kr::sim::EntityKind, kr::sim::kWeaponKinds> kEntityOf{
    kr::sim::EntityKind::None,      kr::sim::EntityKind::None, kr::sim::EntityKind::Rocket,
    kr::sim::EntityKind::Mine,      kr::sim::EntityKind::None, kr::sim::EntityKind::Shell,
    kr::sim::EntityKind::FrostShot, kr::sim::EntityKind::None, kr::sim::EntityKind::Sentry};

// The entity kinds the server's events show spawned, bit k for EntityKind k. EntitySpawned names only the id, so the
// kind is the one its owner's weapon makes: the weapon of the owner's last pickup, as a kart picks up only
// empty-handed (D5) and nothing else spawns entities.
[[nodiscard]] uint32_t entityKindsSpawned(std::span<const SimEvent> events)
{
    std::array<uint8_t, kr::sim::kMaxKarts> held{};
    uint32_t kinds = 0;
    for (const SimEvent& e : events) {
        if (e.kind == EventKind::LootPicked && e.seatA < held.size()) {
            held[e.seatA] = e.reserved;
        } else if (e.kind == EventKind::EntitySpawned && e.seatA < held.size() && held[e.seatA] < kEntityOf.size()) {
            kinds |= 1u << static_cast<unsigned>(kEntityOf[held[e.seatA]]);
        }
    }
    return kinds;
}

[[nodiscard]] SimEvent pickupEvent(Tick tick, uint8_t seat, uint32_t box)
{
    return {tick, EventKind::LootPicked, seat, kr::sim::kNoSeat, static_cast<uint8_t>(kr::sim::WeaponKind::Stinger),
            box};
}

} // namespace

TEST_SUITE("net/combat-gate") {
TEST_CASE("B1 end to end: a tick's KartWrecked and LootPicked reach every client, with no assert")
{
    MatchConfig cfg;
    cfg.rules.combat = true;
    kr::test::server::Rig rig(3, cfg);
    std::vector<kr::test::server::FakeClient*> clients;
    for (int i = 0; i < 3; ++i) {
        clients.push_back(&rig.join());
        clients.back()->autoAck = true;
    }
    REQUIRE(rig.server->started());
    rig.runToTick(rig.server->tick() + 10);

    // The next tick: seat 0's Spike Ring touches seat 1 (a wreck), and seat 2 stands on box 0 with no weapon (a
    // pickup).
    kr::sim::WorldState& w = kr::test::server::liveState(*rig.server);
    const kr::sim::HandlingDef& h = kr::test::server::kDefaultHandling;
    const float ride = kr::sim::rideHeight(h);
    kr::sim::placeKart(w.karts[0], h, {kr::sim::proving::kOpenX, ride, -20.0f}, 0.0f, 0.0f);
    kr::sim::placeKart(w.karts[1], h, {kr::sim::proving::kOpenX + 0.85f, ride, -20.0f}, 0.0f, 0.0f);
    w.karts[0].weapon = static_cast<uint8_t>(kr::sim::WeaponKind::SpikeRing);
    w.karts[0].ammo = 0;
    w.karts[0].weaponCooldown = 100;
    const kr::sim::ArenaDef arena = kr::sim::provingGrounds();
    REQUIRE_FALSE(arena.lootPoints.empty());
    kr::sim::placeKart(w.karts[2], h, arena.lootPoints[0] + kr::core::Vec3{0.0f, ride, 0.0f}, 0.0f, 0.0f);
    const Tick staged = rig.server->tick();
    rig.runToTick(staged + 1);

    std::vector<SimEvent> combat;
    for (const SimEvent& e : rig.events) {
        if (e.tick == staged && (e.kind == EventKind::KartWrecked || e.kind == EventKind::LootPicked)) {
            combat.push_back(e);
        }
    }
    REQUIRE(combat.size() == 2);
    rig.runToTick(staged + 40); // the snapshots after it, acked, on instant links
    for (const auto* c : clients) {
        for (const SimEvent& e : combat) {
            CHECK(c->events.count(e) == 1);
        }
    }
}

TEST_CASE("tallyCombat: a wreck is a death, a credited one a kill, a Void one a void death; a pickup is a pickup")
{
    using kr::sim::DamageCause;
    const std::vector<SimEvent> events{
        wreckEvent(10, 1, 0, DamageCause::Rocket),
        wreckEvent(10, 0, 1, DamageCause::Rocket),
        wreckEvent(20, 2, kr::sim::kNoSeat, DamageCause::Void),
        wreckEvent(30, 3, 4, DamageCause::Void),
        pickupEvent(5, 0, 1),
        {7, EventKind::KartBump, 0, 1, 0, 0},
    };
    const CombatTally t = tallyCombat(events);
    CHECK(t.deaths == 4);
    CHECK(t.kills == 3);
    CHECK(t.voidDeaths == 2);
    CHECK(t.pickups == 1);
}

TEST_CASE("weaponsInUse: a Stinger firing, a Spike Ring on, a rocket and a mine in the world, one bit per kind")
{
    kr::sim::WorldState w = kr::sim::emptyWorld(1);
    CHECK(weaponsInUse(w) == 0);
    w.karts[0].weapon = static_cast<uint8_t>(kr::sim::WeaponKind::Stinger);
    w.karts[0].ammo = kr::sim::kStingerRounds; // held, not firing
    CHECK(weaponsInUse(w) == 0);
    w.karts[0].ammo = kr::sim::kStingerRounds - 1;
    w.karts[1].weapon = static_cast<uint8_t>(kr::sim::WeaponKind::SpikeRing);
    w.karts[1].weaponCooldown = 10;
    CHECK(weaponsInUse(w) == ((1u << 1) | (1u << 4)));
    w.entityCount = 2;
    w.entities[0].kind = kr::sim::EntityKind::Rocket;
    w.entities[1].kind = kr::sim::EntityKind::Mine;
    CHECK(weaponsInUse(w) == 0b11110);
}

TEST_CASE("tallyWrecks: a played wreck is predicted unless its Confirm follows at once; a cancelled one is false")
{
    const SimEvent a = wreckEvent(10, 1, 0, kr::sim::DamageCause::Stinger);
    const SimEvent b = wreckEvent(11, 2, 0, kr::sim::DamageCause::Stinger);
    const SimEvent serverFirst = wreckEvent(12, 3, 0, kr::sim::DamageCause::Mine);
    const SimEvent pickup = pickupEvent(10, 4, 0);
    const std::vector<LedgerAction> actions{
        {LedgerActionKind::Play, a},
        {LedgerActionKind::Play, b},
        {LedgerActionKind::Play, pickup},
        {LedgerActionKind::Play, serverFirst},
        {LedgerActionKind::Confirm, serverFirst},
        {LedgerActionKind::Confirm, a},
        {LedgerActionKind::Cancel, b},
    };
    WreckTally t;
    tallyWrecks(actions, t);
    CHECK(t.predicted == 2);
    CHECK(t.cancelled == 1);
    tallyWrecks(std::vector<LedgerAction>{{LedgerActionKind::Play, a}}, t); // it adds up over pumps
    CHECK(t.predicted == 3);
}

TEST_CASE("matchBlocksAgree: the seats exactly, and each box's readiness at the later tick")
{
    kr::sim::MatchState server{};
    server.seats[2] = {3, 1, 5, 0};
    server.lootReadyTick[0] = 500; // away until 500
    kr::sim::MatchState client = server;
    CHECK(matchBlocksAgree(server, client, 400));
    // A box ready by the later state's tick is written 0 there (review minor 1): the same readiness.
    kr::sim::MatchState later = server;
    later.lootReadyTick[0] = 0;
    CHECK(matchBlocksAgree(server, later, 520));
    CHECK_FALSE(matchBlocksAgree(server, later, 480));
    client.seats[2].score = 4;
    CHECK_FALSE(matchBlocksAgree(server, client, 400));
    client = server;
    client.seats[6].respawnPoint = 1;
    CHECK_FALSE(matchBlocksAgree(server, client, 400));
}

TEST_CASE("--combat: v1's rules (M6 Task 16), the match ending 3 s before the run; not with --realtime")
{
    std::string error;
    const std::vector<std::string_view> args{"--combat", "--seconds", "180", "--fire-every", "30"};
    const auto o = parseSimMatchArgs(args, error);
    REQUIRE(o.has_value());
    CHECK(o->rules.combat);
    CHECK(o->rules.lootWeights == kr::sim::kV1LootWeights); // all 8 weapons from the boxes
    CHECK(o->rules.matchTicks == 177 * 60);
    CHECK(o->firePressEveryTicks == 30);
    const std::vector<std::string_view> plain{"--seconds", "180"};
    CHECK_FALSE(parseSimMatchArgs(plain, error)->rules.combat);
    const std::vector<std::string_view> realtime{"--combat", "--realtime"};
    CHECK_FALSE(parseSimMatchArgs(realtime, error).has_value());
    const std::vector<std::string_view> tooShort{"--combat", "--seconds", "3"};
    CHECK_FALSE(parseSimMatchArgs(tooShort, error).has_value());
}

TEST_CASE("a combat report needs its standings to agree and some combat (a wreck and a pickup), and its JSON adds the "
          "combat keys before budgets_ok")
{
    MatchRunReport r;
    r.clients = r.clientsSynced = 1;
    r.eventsAgree = true;
    REQUIRE(r.budgetsOk());
    CHECK(r.toJson().find("standings_agree") == std::string::npos); // M1's report is unchanged
    r.combat = true;
    r.combatTally = {1, 1, 0, 1};
    CHECK_FALSE(r.budgetsOk());
    r.standingsAgree = true;
    CHECK(r.budgetsOk());
    // Standings agree trivially when nobody scores: a combat run with no wreck, or no pickup, fails (review M2).
    r.combatTally = {0, 0, 0, 1};
    CHECK_FALSE(r.budgetsOk());
    r.combatTally = {1, 1, 0, 0};
    CHECK_FALSE(r.budgetsOk());
    r.combatTally = {3, 4, 1, 6};
    r.weaponsUsed = 4;
    r.predictedWrecks = 8;
    r.cancelledWrecks = 2;
    const std::string json = r.toJson();
    for (const char* key : {"\"kills\": 3", "\"deaths\": 4", "\"void_deaths\": 1", "\"pickups\": 6",
                            "\"weapons_used\": 4", "\"standings_agree\": true", "\"predicted_wrecks\": 8",
                            "\"false_wrecks\": 2", "\"false_wreck_rate\": 0.2500"}) {
        CHECK_MESSAGE(json.find(key) != std::string::npos, key);
    }
    CHECK(json.find("false_wreck_rate") < json.find("budgets_ok"));
}

TEST_CASE("kartrush --sim-match --combat --fire-every 0 exits 1: a combat soak in which nobody fires fails")
{
    // Everything else holds (the events and the standings agree, trivially), so only the combat condition fails it.
    std::string text;
    const std::vector<std::string_view> args{"--combat", "--clients", "2", "--seconds", "10", "--fire-every", "0"};
    CHECK(runSimMatchTo(args, [&text](std::string_view piece) { text += piece; }) == 1);
    INFO(text);
    CHECK(text.find("\"deaths\": 0") != std::string::npos);
    CHECK(text.find("\"events_agree\": true") != std::string::npos);
    CHECK(text.find("\"standings_agree\": true") != std::string::npos);
    CHECK(text.find("\"budgets_ok\": false") != std::string::npos);
}

TEST_CASE("the combat gate: armed karts at 150 +- 20 ms with 2% loss; the events, the standings and the budgets agree")
{
    MatchRunOptions o; // 150 +- 20 ms, 2% loss: the default links
    o.clients = kGateRun.clients;
    o.serverSeats = kGateRun.serverSeats;
    o.seconds = kGateRun.seconds;
    o.firePressEveryTicks = kGatedFireCadenceTicks;
    o.seed = 1;
    o.rules.combat = true;
    o.rules.matchTicks = static_cast<uint32_t>(kGateRun.matchSeconds * kr::sim::kTickHz);
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(o, &detail);

    Tick firstWreck = 0, firstPickup = 0;
    for (const SimEvent& e : detail.audit.serverEvents) {
        Tick& first = e.kind == EventKind::KartWrecked ? firstWreck : firstPickup;
        if ((e.kind == EventKind::KartWrecked || e.kind == EventKind::LootPicked) && first == 0) {
            first = e.tick;
        }
    }
    const double falseRate =
        r.predictedWrecks == 0 ? 0.0 : static_cast<double>(r.cancelledWrecks) / static_cast<double>(r.predictedWrecks);
    MESSAGE(o.clients << " clients + " << o.serverSeats << " server seats, a " << kGateRun.matchSeconds
                      << " s match in " << o.seconds << " s: down peak " << r.downKbpsPeak << " kbps, up peak "
                      << r.upKbpsPeak << " kbps (gates " << kDownKbpsGate << ", " << kUpKbpsGate << "); "
                      << r.combatTally.kills << " kills, " << r.combatTally.deaths << " deaths ("
                      << r.combatTally.voidDeaths << " void), " << r.combatTally.pickups << " pickups, "
                      << r.weaponsUsed << " weapons used; the first wreck on tick " << firstWreck
                      << ", the first pickup on tick " << firstPickup << "; false wrecks " << r.cancelledWrecks
                      << " of " << r.predictedWrecks << " predicted (" << falseRate * 100.0
                      << "%), reported; replay P95 " << r.replayTicksP95 << ", " << r.corrections
                      << " corrections, outbox high water " << r.pendingEventsHighWater);
    INFO(r.toJson());

    // A live match that ran past the end by the judging horizon.
    CHECK(r.clientsSynced == static_cast<uint32_t>(o.clients));
    CHECK(r.silentLinkDirections == 0);
    CHECK(r.serverTicks >= o.rules.matchTicks + kEventAuditHorizonTicks);
    REQUIRE(detail.clients.size() == static_cast<size_t>(o.clients));
    for (const MatchClientDetail& c : detail.clients) {
        INFO("seat " << int{c.seat});
        // Not vacuous: every client confirmed a wreck and a pickup.
        CHECK(c.confirmedWrecks >= 1);
        CHECK(c.confirmedPickups >= 1);
        CHECK(c.downKbpsPeak <= kDownKbpsGate);
        CHECK(c.upKbpsPeak <= kUpKbpsGate);
    }
    CHECK(r.eventsAgree);
    CHECK(r.standingsAgree);
    CHECK(r.eventOverflow == 0);
    CHECK(r.eventsDropped == 0);
    CHECK(r.budgetsOk());
}

TEST_CASE("the v1 gate: all 8 weapons from the boxes over protocol 4, at 150 +- 20 ms with 2% loss (M6 D16, D17)")
{
    MatchRunOptions o; // 150 +- 20 ms, 2% loss: the default links
    o.clients = kGateRun.clients;
    o.serverSeats = kGateRun.serverSeats;
    o.seconds = kGateRun.seconds;
    o.firePressEveryTicks = kGatedFireCadenceTicks; // every seat fires every 15 ticks
    // Seed 2: the first whose match spawns every v1 entity kind. The scripted drivers take 15-19 boxes a match, so
    // seed 1 never rolls Pocket Mines or a Boomer; seeds 1-8 all measured 116-127 kbps down and 33-37 kbps up.
    o.seed = 2;
    o.rules = kr::sim::v1MatchRules(static_cast<uint32_t>(kGateRun.matchSeconds));
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(o, &detail);

    uint32_t picked = 0; // bit k: WeaponKind k came out of a box
    for (const SimEvent& e : detail.audit.serverEvents) {
        if (e.kind == EventKind::LootPicked) {
            picked |= 1u << e.reserved;
        }
    }
    const uint32_t kinds = entityKindsSpawned(detail.audit.serverEvents);
    const auto digits = [](uint32_t mask) { // "1268": bits 1, 2, 6 and 8
        std::string out;
        for (unsigned k = 0; k < 16; ++k) {
            if ((mask & (1u << k)) != 0) {
                out += std::to_string(k);
            }
        }
        return out;
    };
    const auto bit = [](kr::sim::EntityKind k) { return 1u << static_cast<unsigned>(k); };
    const uint32_t v1Kinds = bit(kr::sim::EntityKind::Rocket) | bit(kr::sim::EntityKind::Mine) |
                             bit(kr::sim::EntityKind::Shell) | bit(kr::sim::EntityKind::FrostShot) |
                             bit(kr::sim::EntityKind::Sentry);
    MESSAGE("v1: " << o.clients << " clients + " << o.serverSeats << " server seats, a " << kGateRun.matchSeconds
                   << " s match in " << o.seconds << " s: down peak " << r.downKbpsPeak
                   << " kbps (M3's 120.6), up peak " << r.upKbpsPeak << " kbps (gates " << kDownKbpsGate << ", "
                   << kUpKbpsGate << "); " << r.combatTally.kills << " kills, " << r.combatTally.deaths << " deaths, "
                   << r.combatTally.pickups << " pickups; weapons picked " << digits(picked) << ", " << r.weaponsUsed
                   << " kinds used"
                   << ", entity kinds spawned " << digits(kinds) << "; replay P95 " << r.replayTicksP95 << ", "
                   << r.corrections << " corrections, " << r.resyncs << " resyncs, outbox high water "
                   << r.pendingEventsHighWater << ", budgetsOk " << r.budgetsOk());
    INFO(r.toJson());

    CHECK(r.clientsSynced == static_cast<uint32_t>(o.clients));
    CHECK(r.silentLinkDirections == 0);
    CHECK(r.serverTicks >= o.rules.matchTicks + kEventAuditHorizonTicks);
    REQUIRE(detail.clients.size() == static_cast<size_t>(o.clients));
    for (const MatchClientDetail& c : detail.clients) {
        INFO("seat " << int{c.seat});
        CHECK(c.stats.malformedPackets == 0); // every snapshot decoded: no code lost its high bits
        if (!kSanitized) { // the sanitised run's 15 s v1 match can end with no wreck at all (seen under ASan)
            CHECK(c.confirmedWrecks >= 1);
        }
        CHECK(c.downKbpsPeak <= kDownKbpsGate);
        CHECK(c.upKbpsPeak <= kUpKbpsGate);
    }
    CHECK(r.eventsAgree);
    CHECK(r.standingsAgree);
    CHECK(r.eventOverflow == 0);
    CHECK(r.eventsDropped == 0);
    if (!kSanitized) {           // a 15 s match (the sanitised run) is too short to promise each of the five
        CHECK(kinds == v1Kinds); // every kind of entity v1 makes, on the wire
        CHECK(r.weaponsOk());    // and all 8 weapons seen in use, Sentry's bit 8 included (M6 Task 16)
    }
}
} // TEST_SUITE("net/combat-gate")
