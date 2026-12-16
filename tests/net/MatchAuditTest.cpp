// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The audit of a loopback match (Task 22a), on synthetic logs: each case builds a server that ran 100 ticks and a
// client whose log agrees with it everywhere, breaks one thing, and checks what the audit makes of it. The audit run on
// a real match is MatchHarnessTest.cpp.
#include "net/tools/MatchAudit.hpp"

#include "net/client/PredictedClient.hpp"
#include "net/server/MatchServer.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/EntityState.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <vector>

using namespace kr::net;
using kr::sim::EventKind;
using kr::sim::InputCmd;
using kr::sim::SimEvent;
using kr::sim::Tick;

namespace kr::test {
namespace {

constexpr Tick kEnd = 100;
constexpr uint8_t kThreeSeats = 0b0000'0111;

// The input seat `seat` runs on tick `t`: different for every (tick, seat), so that two logs agree only by being equal.
InputCmd inputOf(Tick t, size_t seat)
{
    InputCmd c;
    c.steer = static_cast<int8_t>(static_cast<int>(t * 3 + seat) % 100 - 50);
    c.throttle = static_cast<int8_t>(static_cast<int>(t + seat * 7) % 100);
    return c;
}

ServerTickRecord serverTick(Tick t, uint8_t occupied)
{
    ServerTickRecord r;
    r.tick = t;
    r.occupiedSeats = occupied;
    for (size_t seat = 0; seat < r.applied.size(); ++seat) {
        if (((occupied >> seat) & 1u) != 0) {
            r.applied[seat].cmd = inputOf(t, seat);
        }
    }
    return r;
}

TickLogEntry clientTick(Tick t, uint8_t occupied)
{
    TickLogEntry e;
    e.tick = t;
    e.occupiedSeats = occupied;
    for (size_t seat = 0; seat < e.used.size(); ++seat) {
        if (((occupied >> seat) & 1u) != 0) {
            e.used[seat] = inputOf(t, seat);
        }
    }
    return e;
}

SimEvent eventAt(Tick t, uint8_t seatA = 0)
{
    SimEvent e;
    e.tick = t;
    e.kind = EventKind::KartBump;
    e.seatA = seatA;
    e.seatB = static_cast<uint8_t>(seatA + 1);
    return e;
}

// A match of kEnd ticks and one client at seat 0, whose log agrees with the server's on every tick, with seats 0-2
// occupied throughout and no join.
AuditInput agreeingMatch()
{
    AuditInput in;
    in.endTick = kEnd;
    AuditInput::Client client;
    client.seat = 0;
    for (Tick t = 0; t < kEnd; ++t) {
        in.serverTicks.push_back(serverTick(t, kThreeSeats));
        client.ticks.push_back(clientTick(t, kThreeSeats));
    }
    in.clients.push_back(std::move(client));
    return in;
}

void reconcile(AuditInput& in, Tick s, Tick p, ReplayTrigger trigger, size_t client = 0)
{
    in.clients[client].reconciles.push_back(ReconcileRecord{s, p, trigger});
}

ServerTickRecord& serverAt(AuditInput& in, Tick t)
{
    return in.serverTicks.at(t);
}

TickLogEntry& clientAt(AuditInput& in, Tick t, size_t client = 0)
{
    return in.clients[client].ticks.at(t);
}

} // namespace
} // namespace kr::test

using namespace kr::test;

TEST_SUITE("net/audit") {
TEST_CASE("a match whose logs agree and which reconciled only by FirstSync or InputMismatch has nothing to report")
{
    AuditInput in = agreeingMatch();
    reconcile(in, 20, 0, ReplayTrigger::FirstSync);
    reconcile(in, 24, 20, ReplayTrigger::InputMismatch);
    reconcile(in, 30, 24, ReplayTrigger::None);
    const AuditResult r = auditMatch(in);
    CHECK(r.spuriousCorrections == 0);
    CHECK(r.excludedWindows == 0);
    CHECK(r.botGuesses == 0);
    CHECK(r.eventsAgree);
}

TEST_CASE("an InputMismatch replay is not spurious, even over a window whose inputs and masks are equal")
{
    AuditInput in = agreeingMatch();
    reconcile(in, 40, 36, ReplayTrigger::InputMismatch);
    const AuditResult r = auditMatch(in);
    CHECK(r.spuriousCorrections == 0);
    CHECK(r.excludedWindows == 0);
}

TEST_CASE("a Resync is never spurious, and a window of no ticks, {S, S, Resync}, is not one either")
{
    AuditInput in = agreeingMatch();
    reconcile(in, 40, 36, ReplayTrigger::Resync);
    reconcile(in, 40, 40, ReplayTrigger::Resync);
    reconcile(in, 50, 40, ReplayTrigger::FirstSync);
    const AuditResult r = auditMatch(in);
    CHECK(r.spuriousCorrections == 0);
    CHECK(r.excludedWindows == 0);
}

TEST_CASE("a StateMismatch whose window ran on the server's inputs and masks is spurious")
{
    AuditInput in = agreeingMatch();
    SUBCASE("a window of two ticks")
    {
        reconcile(in, 40, 38, ReplayTrigger::StateMismatch);
    }
    SUBCASE("a window of many ticks: only the newest snapshot of a pump is reconciled")
    {
        reconcile(in, 40, 22, ReplayTrigger::StateMismatch);
    }
    const AuditResult r = auditMatch(in);
    CHECK(r.spuriousCorrections == 1);
    CHECK(r.excludedWindows == 0);
}

TEST_CASE("a StateMismatch whose window guessed one input wrong is a misprediction: not spurious, not excluded")
{
    AuditInput in = agreeingMatch();
    SUBCASE("the first tick of the window")
    {
        clientAt(in, 38).used[1].steer += 1;
    }
    SUBCASE("the last tick of the window")
    {
        clientAt(in, 39).used[2].throttle += 1;
    }
    SUBCASE("a button")
    {
        clientAt(in, 38).used[0].buttons = kr::sim::kFireHeld;
    }
    SUBCASE("a charge")
    {
        clientAt(in, 39).used[1].charge = 5;
    }
    reconcile(in, 40, 38, ReplayTrigger::StateMismatch);
    const AuditResult r = auditMatch(in);
    CHECK(r.spuriousCorrections == 0);
    CHECK(r.excludedWindows == 0);
}

TEST_CASE("an input outside the window, before P or at S, does not make the window a misprediction")
{
    AuditInput in = agreeingMatch();
    clientAt(in, 37).used[1].steer += 1; // before P
    clientAt(in, 40).used[1].steer += 1; // S itself: the window is [P, S)
    reconcile(in, 40, 38, ReplayTrigger::StateMismatch);
    const AuditResult r = auditMatch(in);
    CHECK(r.spuriousCorrections == 1);
}

TEST_CASE("only the seats the server occupies are compared: an empty seat's input cannot change a state")
{
    AuditInput in = agreeingMatch();
    clientAt(in, 38).used[5].steer = 99; // seat 5 is empty on both sides
    reconcile(in, 40, 38, ReplayTrigger::StateMismatch);
    CHECK(auditMatch(in).spuriousCorrections == 1);
}

TEST_CASE("a window whose seat masks differ is excluded and counted, not judged")
{
    AuditInput in = agreeingMatch();
    SUBCASE("the client holds one seat more, on one tick of the window")
    {
        clientAt(in, 39).occupiedSeats = 0b0000'1111;
    }
    SUBCASE("the client holds one seat less, on every tick")
    {
        for (Tick t = 36; t < 40; ++t) {
            clientAt(in, t).occupiedSeats = 0b0000'0011;
        }
    }
    reconcile(in, 40, 36, ReplayTrigger::StateMismatch);
    const AuditResult r = auditMatch(in);
    CHECK(r.spuriousCorrections == 0);
    CHECK(r.excludedWindows == 1);
}

TEST_CASE("a window in which a seat joined is excluded; a join on P or after S is not in it")
{
    AuditInput in = agreeingMatch();
    reconcile(in, 40, 36, ReplayTrigger::StateMismatch);
    SUBCASE("a join at P + 1, the first tick after P")
    {
        serverAt(in, 37).joinedSeats = 0b0000'1000;
        const AuditResult r = auditMatch(in);
        CHECK(r.spuriousCorrections == 0);
        CHECK(r.excludedWindows == 1);
    }
    SUBCASE("a join at S: it is in the snapshot at S, which the client's prediction lacks")
    {
        serverAt(in, 40).joinedSeats = 0b0000'1000;
        const AuditResult r = auditMatch(in);
        CHECK(r.spuriousCorrections == 0);
        CHECK(r.excludedWindows == 1);
    }
    SUBCASE("a join at P: it is in the snapshot at P, which the window starts from")
    {
        serverAt(in, 36).joinedSeats = 0b0000'1000;
        const AuditResult r = auditMatch(in);
        CHECK(r.spuriousCorrections == 1);
        CHECK(r.excludedWindows == 0);
    }
    SUBCASE("a join at S + 1: after the window")
    {
        serverAt(in, 41).joinedSeats = 0b0000'1000;
        const AuditResult r = auditMatch(in);
        CHECK(r.spuriousCorrections == 1);
        CHECK(r.excludedWindows == 0);
    }
}

TEST_CASE("an InputMismatch window that contains a join is not counted as excluded: only judged windows are")
{
    AuditInput in = agreeingMatch();
    serverAt(in, 37).joinedSeats = 0b0000'1000;
    reconcile(in, 40, 36, ReplayTrigger::InputMismatch);
    const AuditResult r = auditMatch(in);
    CHECK(r.spuriousCorrections == 0);
    CHECK(r.excludedWindows == 0);
}

TEST_CASE("a window with a tick missing from either log cannot be judged: it is excluded, never spurious")
{
    AuditInput in = agreeingMatch();
    reconcile(in, 40, 36, ReplayTrigger::StateMismatch);
    SUBCASE("the client never logged tick 38")
    {
        auto& ticks = in.clients[0].ticks;
        ticks.erase(ticks.begin() + 38);
    }
    SUBCASE("the server has no record of tick 38")
    {
        in.serverTicks.erase(in.serverTicks.begin() + 38);
    }
    const AuditResult r = auditMatch(in);
    CHECK(r.spuriousCorrections == 0);
    CHECK(r.excludedWindows == 1);
}

TEST_CASE("the entry logged last for a tick stands: a replay's inputs replace the first run's")
{
    AuditInput in = agreeingMatch();
    reconcile(in, 40, 36, ReplayTrigger::StateMismatch);
    SUBCASE("a guess in the first run, the server's input in the replay: the window ran on the server's inputs")
    {
        in.clients[0].ticks[38].used[1].steer += 1; // pass 0, wrong
        TickLogEntry replay = clientTick(38, kThreeSeats);
        replay.pass = 1;
        in.clients[0].ticks.push_back(replay);
        CHECK(auditMatch(in).spuriousCorrections == 1);
    }
    SUBCASE("the server's input in the first run, a wrong one in the replay: it ran on a guess")
    {
        TickLogEntry replay = clientTick(38, kThreeSeats);
        replay.pass = 1;
        replay.used[1].steer += 1;
        in.clients[0].ticks.push_back(replay);
        const AuditResult r = auditMatch(in);
        CHECK(r.spuriousCorrections == 0);
        CHECK(r.excludedWindows == 0);
    }
}

TEST_CASE("each StateMismatch window is judged on its own, and the counts add up over the clients")
{
    AuditInput in = agreeingMatch();
    in.clients.push_back(in.clients[0]);
    in.clients[1].seat = 1;
    reconcile(in, 40, 36, ReplayTrigger::StateMismatch, 0); // spurious
    reconcile(in, 60, 56, ReplayTrigger::StateMismatch, 0);
    clientAt(in, 57, 0).used[1].steer += 1;                 // ... but this one guessed wrong: a misprediction
    reconcile(in, 40, 36, ReplayTrigger::StateMismatch, 1); // spurious on client 1 too
    serverAt(in, 70).joinedSeats = 0b0001'0000;
    reconcile(in, 72, 68, ReplayTrigger::StateMismatch, 1); // a seat joined at 70, inside (68, 72]: excluded
    const AuditResult r = auditMatch(in);
    CHECK(r.spuriousCorrections == 2);
    CHECK(r.excludedWindows == 1);
}

TEST_CASE("bot guesses count every tick from tick 0, and only the server-driven seats")
{
    AuditInput in = agreeingMatch();
    in.serverDrivenSeats = 0b0000'0100; // seat 2 is a brain
    SUBCASE("a guess at tick 0 counts")
    {
        clientAt(in, 0).guessedSeats = 0b0000'0100;
        CHECK(auditMatch(in).botGuesses == 1);
    }
    SUBCASE("every tick counts: no warm-up is skipped")
    {
        for (Tick t = 0; t < 12; ++t) {
            clientAt(in, t).guessedSeats = 0b0000'0100;
        }
        CHECK(auditMatch(in).botGuesses == 12);
    }
    SUBCASE("a guessed seat that is not server-driven does not count")
    {
        for (Tick t = 0; t < 30; ++t) {
            clientAt(in, t).guessedSeats = 0b0000'0010;
        }
        CHECK(auditMatch(in).botGuesses == 0);
    }
    SUBCASE("two server-driven seats guessed on one tick are two guesses")
    {
        in.serverDrivenSeats = 0b0000'0110;
        clientAt(in, 5).guessedSeats = 0b0000'0110;
        clientAt(in, 6).guessedSeats = 0b0000'0010;
        CHECK(auditMatch(in).botGuesses == 3);
    }
    SUBCASE("only the last pass of a tick counts: a replay that knew the input removes the guess")
    {
        clientAt(in, 8).guessedSeats = 0b0000'0100;
        TickLogEntry replay = clientTick(8, kThreeSeats);
        replay.pass = 1; // guessedSeats 0
        in.clients[0].ticks.push_back(replay);
        CHECK(auditMatch(in).botGuesses == 0);
    }
    SUBCASE("with no server-driven seat, nothing is a bot guess")
    {
        in.serverDrivenSeats = 0;
        clientAt(in, 3).guessedSeats = 0b0000'0100;
        CHECK(auditMatch(in).botGuesses == 0);
    }
    SUBCASE("the guesses of every client add up")
    {
        in.clients.push_back(in.clients[0]);
        clientAt(in, 4, 0).guessedSeats = 0b0000'0100;
        clientAt(in, 4, 1).guessedSeats = 0b0000'0100;
        clientAt(in, 9, 1).guessedSeats = 0b0000'0100;
        CHECK(auditMatch(in).botGuesses == 3);
    }
}

TEST_CASE("events agree only up to 120 ticks before the end")
{
    AuditInput in = agreeingMatch(); // endTick 100: nothing is judged, as 100 < 120
    in.serverEvents = {eventAt(10), eventAt(50)};
    CHECK(auditMatch(in).eventsAgree);

    in.endTick = 400; // judged up to tick 280
    in.clients[0].confirmed = {eventAt(10), eventAt(50)};
    in.serverEvents = {eventAt(10), eventAt(50)};
    CHECK(auditMatch(in).eventsAgree);

    SUBCASE("an event the client never confirmed, within the horizon")
    {
        in.serverEvents.push_back(eventAt(280));
        CHECK_FALSE(auditMatch(in).eventsAgree);
    }
    SUBCASE("an event the client never confirmed, after the horizon, is still in flight")
    {
        in.serverEvents.push_back(eventAt(281));
        in.serverEvents.push_back(eventAt(399));
        CHECK(auditMatch(in).eventsAgree);
    }
    SUBCASE("an event the client confirmed and the server never had, within the horizon")
    {
        in.clients[0].confirmed.push_back(eventAt(120, 3));
        CHECK_FALSE(auditMatch(in).eventsAgree);
    }
    SUBCASE("a confirmation after the horizon that the server has not is not judged")
    {
        in.clients[0].confirmed.push_back(eventAt(300));
        CHECK(auditMatch(in).eventsAgree);
    }
    SUBCASE("a seat or kind that differs is another event")
    {
        in.clients[0].confirmed[1].seatA = 4;
        CHECK_FALSE(auditMatch(in).eventsAgree);
    }
    SUBCASE("repeats and any order make no difference: the ledger may confirm an event again after a resend")
    {
        in.clients[0].confirmed = {eventAt(50), eventAt(10), eventAt(50), eventAt(10), eventAt(10)};
        CHECK(auditMatch(in).eventsAgree);
    }
    SUBCASE("every client must agree, not only the first")
    {
        in.clients.push_back(in.clients[0]);
        in.clients[1].confirmed.pop_back();
        CHECK_FALSE(auditMatch(in).eventsAgree);
    }
}

TEST_CASE("the horizon is exact: endTick - 120 is judged and endTick - 119 is not")
{
    AuditInput in = agreeingMatch();
    in.endTick = 200;
    in.serverEvents = {eventAt(80)};
    CHECK_FALSE(auditMatch(in).eventsAgree); // 200 - 120 = 80, judged
    in.serverEvents = {eventAt(81)};
    CHECK(auditMatch(in).eventsAgree);
}

TEST_CASE("a match with no client has no event to disagree about")
{
    AuditInput in;
    in.endTick = 500;
    in.serverEvents = {eventAt(10)};
    in.serverDrivenSeats = 0xFF;
    const AuditResult r = auditMatch(in);
    CHECK(r.eventsAgree);
    CHECK(r.spuriousCorrections == 0);
    CHECK(r.botGuesses == 0);
}

TEST_CASE("weaponsInUse (M6 Task 16): a Boomer's shell, a Frost shot, Overdrive on and a Sentry; Sentry's bit 8 counts")
{
    using kr::sim::EntityKind;
    using kr::sim::WeaponKind;
    const auto bit = [](WeaponKind k) { return static_cast<uint16_t>(1u << static_cast<unsigned>(k)); };
    kr::sim::WorldState w = kr::sim::emptyWorld(1);
    w.karts[2].weapon = static_cast<uint8_t>(WeaponKind::Overdrive);
    w.karts[2].ammo = 1; // held, not pressed
    w.karts[2].weaponCooldown = 0;
    CHECK(weaponsInUse(w) == 0);
    w.karts[2].ammo = 0; // pressed: on while its cooldown runs
    w.karts[2].weaponCooldown = 300;
    CHECK(weaponsInUse(w) == bit(WeaponKind::Overdrive));
    w.entityCount = 1;
    w.entities[0].kind = EntityKind::Sentry;
    CHECK(weaponsInUse(w) == (bit(WeaponKind::Overdrive) | bit(WeaponKind::Sentry)));
    CHECK(bit(WeaponKind::Sentry) == 0x100); // past a u8

    // Every v1 kind at once: bits 1-8, eight kinds.
    w.karts[0].weapon = static_cast<uint8_t>(WeaponKind::Stinger);
    w.karts[0].ammo = kr::sim::kStingerRounds - 1;
    w.karts[1].weapon = static_cast<uint8_t>(WeaponKind::SpikeRing);
    w.karts[1].weaponCooldown = 10;
    const EntityKind kinds[] = {EntityKind::Sentry, EntityKind::Rocket, EntityKind::Mine, EntityKind::Shell,
                                EntityKind::FrostShot};
    w.entityCount = 0;
    for (const EntityKind k : kinds) {
        w.entities[w.entityCount++].kind = k;
    }
    const uint16_t all = weaponsInUse(w);
    CHECK(all == 0x1FE);
    CHECK(std::popcount(all) == kr::sim::kWeaponKinds - 1);
}
} // TEST_SUITE("net/audit")
