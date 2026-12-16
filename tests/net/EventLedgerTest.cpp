// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The presentation ledger (ADR-001, ADR-004): plays each event once, ignores repeats when a rollback replays ticks,
// and fades out a predicted event that a correction does not reproduce.
#include "net/client/EventLedger.hpp"

#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <initializer_list>
#include <optional>
#include <span>
#include <vector>

using kr::net::EventLedger;
using kr::net::LedgerAction;
using kr::net::LedgerActionKind;
using kr::sim::EventKind;
using kr::sim::SimEvent;
using kr::sim::Tick;

namespace kr::test {
namespace {

SimEvent bump(Tick tick, uint8_t seatA = 0, uint8_t seatB = 1)
{
    SimEvent e;
    e.tick = tick;
    e.kind = EventKind::KartBump;
    e.seatA = seatA;
    e.seatB = seatB;
    return e;
}

SimEvent spawned(Tick tick, uint32_t entity)
{
    SimEvent e;
    e.tick = tick;
    e.kind = EventKind::EntitySpawned;
    e.seatA = 2;
    e.entity = entity;
    return e;
}

// M5 D14: seat `victim` wrecked by seat 0 on `tick`.
SimEvent wreck(Tick tick, uint8_t victim = 1)
{
    SimEvent e;
    e.tick = tick;
    e.kind = EventKind::KartWrecked;
    e.seatA = victim;
    e.seatB = 0;
    return e;
}

std::span<const SimEvent> view(const std::vector<SimEvent>& v)
{
    return std::span<const SimEvent>{v};
}

std::vector<LedgerActionKind> kinds(const EventLedger& ledger)
{
    std::vector<LedgerActionKind> out;
    for (const LedgerAction& a : ledger.actions())
        out.push_back(a.kind);
    return out;
}

std::vector<SimEvent> eventsOf(const EventLedger& ledger)
{
    std::vector<SimEvent> out;
    for (const LedgerAction& a : ledger.actions())
        out.push_back(a.event);
    return out;
}

// A replay that runs the ticks from..to and re-emits the given events on their own ticks, as the client does.
void replay(EventLedger& ledger, Tick from, Tick to, const std::vector<SimEvent>& reEmitted)
{
    ledger.beginReplay(from);
    for (Tick t = from; t <= to; ++t) {
        std::vector<SimEvent> thisTick;
        for (const SimEvent& e : reEmitted)
            if (e.tick == t)
                thisTick.push_back(e);
        ledger.onPredicted(t, view(thisTick));
    }
    ledger.endReplay();
}

using Kinds = std::vector<LedgerActionKind>;
constexpr LedgerActionKind Play = LedgerActionKind::Play;
constexpr LedgerActionKind Confirm = LedgerActionKind::Confirm;
constexpr LedgerActionKind Cancel = LedgerActionKind::Cancel;

} // namespace
} // namespace kr::test

namespace t = kr::test;

TEST_SUITE("net/client-state") {
TEST_CASE("ledger: a predicted event plays once, and a repeat of it is ignored")
{
    EventLedger ledger;
    const std::vector<SimEvent> ev{t::bump(100)};

    ledger.onPredicted(100, t::view(ev));
    REQUIRE(ledger.actions().size() == 1);
    CHECK(ledger.actions()[0].kind == LedgerActionKind::Play);
    CHECK(ledger.actions()[0].event == t::bump(100));

    ledger.onPredicted(100, t::view(ev));
    ledger.onPredicted(101, t::view(ev));
    CHECK(ledger.actions().size() == 1);
}

TEST_CASE("ledger: a tick with no events does nothing")
{
    EventLedger ledger;
    ledger.onPredicted(100, {});
    ledger.onConfirmed({});
    ledger.beginReplay(90);
    ledger.endReplay();
    CHECK(ledger.actions().empty());
    CHECK(ledger.size() == 0);
}

TEST_CASE("ledger: a replay that re-emits the event adds no action")
{
    EventLedger ledger;
    const std::vector<SimEvent> ev{t::bump(100)};
    ledger.onPredicted(100, t::view(ev));
    ledger.clearActions();

    t::replay(ledger, 98, 105, ev);

    CHECK(ledger.actions().empty());
}

TEST_CASE("ledger: a replay without the event cancels it, once")
{
    EventLedger ledger;
    const std::vector<SimEvent> ev{t::bump(100)};
    ledger.onPredicted(100, t::view(ev));
    ledger.clearActions();

    t::replay(ledger, 98, 105, {});

    REQUIRE(ledger.actions().size() == 1);
    CHECK(ledger.actions()[0].kind == LedgerActionKind::Cancel);
    CHECK(ledger.actions()[0].event == t::bump(100));

    // The event is gone from the ledger: a second replay has nothing left to cancel.
    ledger.clearActions();
    t::replay(ledger, 98, 105, {});
    CHECK(ledger.actions().empty());
}

TEST_CASE("ledger: a cancelled event that a later replay reproduces plays again")
{
    EventLedger ledger;
    const std::vector<SimEvent> ev{t::bump(100)};
    ledger.onPredicted(100, t::view(ev));
    t::replay(ledger, 98, 105, {});
    ledger.clearActions();

    t::replay(ledger, 99, 106, ev);

    CHECK(t::kinds(ledger) == t::Kinds{t::Play});
}

TEST_CASE("ledger: a confirmed event that was never predicted plays, then confirms")
{
    EventLedger ledger;
    const std::vector<SimEvent> ev{t::bump(100)};

    ledger.onConfirmed(t::view(ev));

    CHECK(t::kinds(ledger) == t::Kinds{t::Play, t::Confirm});
    CHECK(t::eventsOf(ledger) == std::vector<SimEvent>{t::bump(100), t::bump(100)});
}

TEST_CASE("ledger: a repeat of a confirmed event does nothing")
{
    EventLedger ledger;
    const std::vector<SimEvent> ev{t::bump(100)};
    ledger.onConfirmed(t::view(ev));
    ledger.clearActions();

    ledger.onConfirmed(t::view(ev));
    ledger.onConfirmed(t::view(ev));
    ledger.onPredicted(100, t::view(ev));

    CHECK(ledger.actions().empty());
}

TEST_CASE("ledger: an event predicted and then confirmed is confirmed, not played again")
{
    EventLedger ledger;
    const std::vector<SimEvent> ev{t::bump(100)};
    ledger.onPredicted(100, t::view(ev));
    ledger.clearActions();

    ledger.onConfirmed(t::view(ev));

    CHECK(t::kinds(ledger) == t::Kinds{t::Confirm});
    CHECK(ledger.actions()[0].event == t::bump(100));
}

TEST_CASE("ledger: a confirmed event is never cancelled by a later replay that lacks it")
{
    SUBCASE("predicted first")
    {
        EventLedger ledger;
        const std::vector<SimEvent> ev{t::bump(100)};
        ledger.onPredicted(100, t::view(ev));
        ledger.onConfirmed(t::view(ev));
        ledger.clearActions();

        t::replay(ledger, 98, 105, {});

        CHECK(ledger.actions().empty());
    }
    SUBCASE("confirmed without ever being predicted")
    {
        EventLedger ledger;
        const std::vector<SimEvent> ev{t::bump(100)};
        ledger.onConfirmed(t::view(ev));
        ledger.clearActions();

        t::replay(ledger, 98, 105, {});

        CHECK(ledger.actions().empty());
    }
    SUBCASE("confirmed while the replay runs")
    {
        EventLedger ledger;
        const std::vector<SimEvent> ev{t::bump(100)};
        ledger.onPredicted(100, t::view(ev));
        ledger.clearActions();

        ledger.beginReplay(98);
        ledger.onConfirmed(t::view(ev));
        ledger.endReplay();

        CHECK(t::kinds(ledger) == t::Kinds{t::Confirm});
    }
}

TEST_CASE("ledger: a replay only judges the ticks it replays")
{
    EventLedger ledger;
    const std::vector<SimEvent> ev{t::bump(97), t::bump(98), t::bump(99)};
    ledger.onPredicted(97, t::view(ev));
    ledger.clearActions();

    // From tick 98: tick 97 is before the replay, so its event is not judged; 98 is the first replayed tick.
    t::replay(ledger, 98, 105, {});

    REQUIRE(ledger.actions().size() == 2);
    CHECK(ledger.actions()[0].kind == LedgerActionKind::Cancel);
    CHECK(ledger.actions()[0].event == t::bump(98));
    CHECK(ledger.actions()[1].event == t::bump(99));
}

TEST_CASE("ledger: a replay cancels what it lost and plays what it newly produced")
{
    EventLedger ledger;
    const std::vector<SimEvent> predicted{t::bump(100, 0, 1), t::spawned(101, 5)};
    ledger.onPredicted(100, t::view(predicted));
    ledger.clearActions();

    // The correction keeps the spawn, loses the bump between seats 0 and 1, and bumps seats 0 and 4 instead.
    t::replay(ledger, 98, 105, {t::spawned(101, 5), t::bump(102, 0, 4)});

    REQUIRE(ledger.actions().size() == 2);
    CHECK(ledger.actions()[0].kind == LedgerActionKind::Play);
    CHECK(ledger.actions()[0].event == t::bump(102, 0, 4));
    CHECK(ledger.actions()[1].kind == LedgerActionKind::Cancel);
    CHECK(ledger.actions()[1].event == t::bump(100, 0, 1));
}

TEST_CASE("ledger: events that differ in any field are different events")
{
    EventLedger ledger;
    SimEvent a = t::bump(100, 0, 1);
    SimEvent b = a;
    b.seatB = 2;
    SimEvent c = a;
    c.tick = 101;
    SimEvent d = a;
    d.kind = EventKind::EntityHitKart;
    SimEvent e = a;
    e.entity = 9;
    const std::vector<SimEvent> all{a, b, c, d, e};

    ledger.onPredicted(100, t::view(all));

    CHECK(ledger.actions().size() == 5);
    CHECK(ledger.size() == 5);
}

TEST_CASE("ledger: the same event twice in one call plays once")
{
    EventLedger ledger;
    const std::vector<SimEvent> twice{t::bump(100), t::bump(100)};
    ledger.onPredicted(100, t::view(twice));
    CHECK(ledger.actions().size() == 1);

    EventLedger other;
    other.onConfirmed(t::view(twice));
    CHECK(t::kinds(other) == t::Kinds{t::Play, t::Confirm});
}

TEST_CASE("ledger: cancels come in event order, whatever order the events were predicted in")
{
    EventLedger ledger;
    for (Tick tk : {105u, 101u, 103u})
        ledger.onPredicted(tk, std::vector<SimEvent>{t::bump(tk)});
    ledger.clearActions();

    t::replay(ledger, 100, 110, {});

    CHECK(t::kinds(ledger) == t::Kinds{t::Cancel, t::Cancel, t::Cancel});
    CHECK(t::eventsOf(ledger) == std::vector<SimEvent>{t::bump(101), t::bump(103), t::bump(105)});
}

TEST_CASE("ledger: endReplay without a replay does nothing, and beginReplay twice restarts it")
{
    EventLedger ledger;
    const std::vector<SimEvent> ev{t::bump(100)};
    ledger.onPredicted(60, std::vector<SimEvent>{t::bump(60)});
    ledger.onPredicted(100, t::view(ev));
    ledger.clearActions();

    ledger.endReplay();
    CHECK(ledger.actions().empty());

    // The second beginReplay starts the replay over, from its own tick: tick 60 is not in [98, ...).
    ledger.beginReplay(50);
    ledger.beginReplay(98);
    ledger.onPredicted(100, t::view(ev));
    ledger.endReplay();
    CHECK(ledger.actions().empty());

    // And a stray endReplay after that finds no replay open: it must not cancel anything.
    ledger.endReplay();
    CHECK(ledger.actions().empty());
}

TEST_CASE("ledger: the actions wait to be drained, in order, until clearActions")
{
    EventLedger ledger;
    ledger.onPredicted(100, std::vector<SimEvent>{t::bump(100)});
    ledger.onPredicted(101, std::vector<SimEvent>{t::bump(101)});
    ledger.onConfirmed(std::vector<SimEvent>{t::bump(100)});

    CHECK(t::kinds(ledger) == t::Kinds{t::Play, t::Play, t::Confirm});

    ledger.clearActions();
    CHECK(ledger.actions().empty());
    // Clearing the actions does not make the ledger forget the events.
    ledger.onPredicted(100, std::vector<SimEvent>{t::bump(100)});
    CHECK(ledger.actions().empty());
}

TEST_CASE("ledger: forgetBefore drops old keys and bounds memory")
{
    EventLedger ledger;
    for (Tick tk = 100; tk < 200; ++tk)
        ledger.onPredicted(tk, std::vector<SimEvent>{t::bump(tk)});
    REQUIRE(ledger.size() == 100);
    CHECK(ledger.oldestKeyTick() == std::optional<Tick>{100});

    ledger.forgetBefore(150);

    CHECK(ledger.size() == 50);
    CHECK(ledger.oldestKeyTick() == std::optional<Tick>{150});

    ledger.forgetBefore(150); // idempotent
    CHECK(ledger.size() == 50);
    ledger.forgetBefore(1000);
    CHECK(ledger.size() == 0);
    CHECK_FALSE(ledger.oldestKeyTick().has_value());
}

TEST_CASE("ledger: a forgotten event is new again")
{
    EventLedger ledger;
    ledger.onPredicted(100, std::vector<SimEvent>{t::bump(100)});
    ledger.clearActions();

    ledger.forgetBefore(101);
    ledger.onPredicted(100, std::vector<SimEvent>{t::bump(100)});

    CHECK(t::kinds(ledger) == t::Kinds{t::Play});
}

TEST_CASE("ledger: forgetBefore keeps the key at the boundary tick")
{
    EventLedger ledger;
    ledger.onPredicted(149, std::vector<SimEvent>{t::bump(149)});
    ledger.onPredicted(150, std::vector<SimEvent>{t::bump(150)});

    ledger.forgetBefore(150);

    CHECK(ledger.size() == 1);
    CHECK(ledger.oldestKeyTick() == std::optional<Tick>{150});
}

TEST_CASE("ledger: a wrapped horizon, as an unsigned 'tick - 184' at the start of a match, is ignored")
{
    EventLedger ledger;
    ledger.onPredicted(40, std::vector<SimEvent>{t::bump(40)});
    ledger.onPredicted(90, std::vector<SimEvent>{t::bump(90)});

    const Tick predictedTick = 90;
    const Tick wrapped = predictedTick - 64 - 120; // unsigned, so it wraps to about 4.29 billion
    ledger.forgetBefore(wrapped);

    CHECK(ledger.size() == 2);
}

TEST_CASE("ledger: a cancelled event that the server then confirms plays and confirms")
{
    EventLedger ledger;
    const std::vector<SimEvent> ev{t::bump(100)};
    ledger.onPredicted(100, t::view(ev));
    t::replay(ledger, 98, 105, {});
    ledger.clearActions();

    ledger.onConfirmed(t::view(ev));

    CHECK(t::kinds(ledger) == t::Kinds{t::Play, t::Confirm});
}

TEST_CASE("ledger: a whole play-through, as the client drives it")
{
    EventLedger ledger;
    const SimEvent bumpA = t::bump(100, 0, 1);
    const SimEvent bumpB = t::bump(103, 2, 3);

    // The client predicts both bumps as it runs ticks 99..104.
    for (Tick tk = 99; tk <= 104; ++tk) {
        std::vector<SimEvent> now;
        if (tk == 100)
            now.push_back(bumpA);
        if (tk == 103)
            now.push_back(bumpB);
        ledger.onPredicted(tk, t::view(now));
    }
    CHECK(t::kinds(ledger) == t::Kinds{t::Play, t::Play});
    ledger.clearActions();

    // A snapshot confirms A, and shows that B never happened: it restores and replays from tick 99 to 104.
    ledger.onConfirmed(std::vector<SimEvent>{bumpA});
    t::replay(ledger, 99, 104, {bumpA});

    CHECK(t::kinds(ledger) == t::Kinds{t::Confirm, t::Cancel});
    CHECK(t::eventsOf(ledger) == std::vector<SimEvent>{bumpA, bumpB});
}
TEST_CASE("ledger: a key re-emitted by one replay is judged afresh by the next")
{
    EventLedger ledger;
    const std::vector<SimEvent> ev{t::bump(100)};
    ledger.onPredicted(100, t::view(ev));
    ledger.clearActions();
    t::replay(ledger, 98, 105, ev);
    CHECK(ledger.actions().empty());
    t::replay(ledger, 98, 105, {});
    REQUIRE(ledger.actions().size() == 1);
    CHECK(ledger.actions()[0].kind == LedgerActionKind::Cancel);
}

TEST_CASE("ledger: cancelUnconfirmedBefore cancels a predicted key once the horizon passes its tick")
{
    EventLedger ledger;
    ledger.onPredicted(100, std::vector<SimEvent>{t::bump(100)});
    ledger.clearActions();

    // The horizon is exclusive: a key at the horizon is still within the delivery window.
    ledger.cancelUnconfirmedBefore(100);
    CHECK(ledger.actions().empty());
    CHECK(ledger.size() == 1);

    ledger.cancelUnconfirmedBefore(101);
    REQUIRE(ledger.actions().size() == 1);
    CHECK(ledger.actions()[0].kind == LedgerActionKind::Cancel);
    CHECK(ledger.actions()[0].event == t::bump(100));
    CHECK(ledger.size() == 0);

    // The key is gone, so a second call has nothing to cancel.
    ledger.clearActions();
    ledger.cancelUnconfirmedBefore(101);
    ledger.cancelUnconfirmedBefore(1000);
    CHECK(ledger.actions().empty());

    // A confirmation that still arrives later finds an unknown key: Play, then Confirm.
    ledger.onConfirmed(std::vector<SimEvent>{t::bump(100)});
    CHECK(t::kinds(ledger) == t::Kinds{t::Play, t::Confirm});
}

TEST_CASE("ledger: cancelUnconfirmedBefore never cancels a confirmed key")
{
    SUBCASE("predicted first")
    {
        EventLedger ledger;
        ledger.onPredicted(100, std::vector<SimEvent>{t::bump(100)});
        ledger.onConfirmed(std::vector<SimEvent>{t::bump(100)});
        ledger.clearActions();

        ledger.cancelUnconfirmedBefore(200);

        CHECK(ledger.actions().empty());
        CHECK(ledger.size() == 1);
    }
    SUBCASE("confirmed without ever being predicted")
    {
        EventLedger ledger;
        ledger.onConfirmed(std::vector<SimEvent>{t::bump(100)});
        ledger.clearActions();

        ledger.cancelUnconfirmedBefore(200);

        CHECK(ledger.actions().empty());
        CHECK(ledger.size() == 1);
    }
}

TEST_CASE("ledger: cancelUnconfirmedBefore cancels the keys below the horizon, in key order, and keeps the rest")
{
    EventLedger ledger;
    const SimEvent hit = [] {
        SimEvent e;
        e.tick = 140;
        e.kind = EventKind::EntityHitKart;
        e.seatA = 3;
        e.entity = 7;
        return e;
    }();
    const SimEvent bumpAt120 = t::bump(120);
    const SimEvent spawnAt120 = t::spawned(120, 5); // the same tick as bumpAt120, a later kind
    const SimEvent atHorizon = t::bump(150);
    // Predicted out of order, so that key order is not insertion order.
    for (const SimEvent& e : {hit, atHorizon, spawnAt120, bumpAt120})
        ledger.onPredicted(e.tick, std::vector<SimEvent>{e});
    ledger.clearActions();

    ledger.cancelUnconfirmedBefore(150);

    CHECK(t::kinds(ledger) == t::Kinds{t::Cancel, t::Cancel, t::Cancel});
    CHECK(t::eventsOf(ledger) == std::vector<SimEvent>{bumpAt120, spawnAt120, hit});
    CHECK(ledger.size() == 1);
    CHECK(ledger.oldestKeyTick() == std::optional<Tick>{150});
}

TEST_CASE("ledger: cancelUnconfirmedBefore skips a confirmed key among unconfirmed ones")
{
    EventLedger ledger;
    ledger.onPredicted(100, std::vector<SimEvent>{t::bump(100)});
    ledger.onPredicted(101, std::vector<SimEvent>{t::bump(101)});
    ledger.onPredicted(102, std::vector<SimEvent>{t::bump(102)});
    ledger.onConfirmed(std::vector<SimEvent>{t::bump(101)});
    ledger.clearActions();

    ledger.cancelUnconfirmedBefore(200);

    CHECK(t::eventsOf(ledger) == std::vector<SimEvent>{t::bump(100), t::bump(102)});
    CHECK(ledger.size() == 1);
}

TEST_CASE("ledger: a wrapped cancel horizon, an unsigned 'S - 90' early in a match, cancels nothing")
{
    EventLedger ledger;
    ledger.onPredicted(40, std::vector<SimEvent>{t::bump(40)});
    ledger.clearActions();

    const Tick snapshotTick = 30;
    ledger.cancelUnconfirmedBefore(snapshotTick - kr::net::kEventCancelHorizonTicks); // wraps to about 4.29 billion

    CHECK(ledger.actions().empty());
    CHECK(ledger.size() == 1);
}

TEST_CASE("ledger: endReplay(b) judges only the ticks before b, and leaves a key at b or later alone (N2)")
{
    EventLedger ledger;
    const std::vector<SimEvent> predicted{t::bump(100), t::bump(104), t::spawned(105, 5)};
    ledger.onPredicted(100, t::view(predicted));
    ledger.clearActions();

    // A replay that ran ticks 100 to 103 and re-emitted nothing, as a resync that moves the clock back to 104 does.
    ledger.beginReplay(100);
    for (Tick tick = 100; tick < 104; ++tick)
        ledger.onPredicted(tick, {});
    ledger.endReplay(104);

    REQUIRE(ledger.actions().size() == 1);
    CHECK(ledger.actions()[0].kind == LedgerActionKind::Cancel);
    CHECK(ledger.actions()[0].event == t::bump(100));
    CHECK(ledger.size() == 2);

    // When the clock runs 104 and 105 again, their keys are already known: no second Play.
    ledger.clearActions();
    ledger.onPredicted(104, t::view(std::vector<SimEvent>{t::bump(104)}));
    ledger.onPredicted(105, t::view(std::vector<SimEvent>{t::spawned(105, 5)}));
    CHECK(ledger.actions().empty());
}

TEST_CASE("ledger: the cancel horizon is 1.5 s and falls inside the forget margin, so a key is cancelled before it is "
          "forgotten")
{
    CHECK(kr::net::kEventCancelHorizonTicks == 90);
    CHECK(kr::net::kEventCancelHorizonTicks < kr::net::kLedgerForgetMarginTicks);
    CHECK(kr::net::kLedgerForgetMarginTicks == 120);
}

// ---- M5 D14 (Task 6): the wreck hold ----

TEST_CASE("ledger D14: an uncertain wreck is tentative: no action, and tentativeWreckTick names it")
{
    EventLedger ledger;
    ledger.onPredicted(100, t::view({t::wreck(100, 1)}), false);
    CHECK(ledger.actions().empty());
    CHECK(ledger.tentativeWreckTick(1) == Tick{100});
    CHECK_FALSE(ledger.tentativeWreckTick(0).has_value());
    CHECK(ledger.tentativeDropped() == 0);
    // Re-emitted, still uncertain: still nothing.
    ledger.onPredicted(100, t::view({t::wreck(100, 1)}), false);
    CHECK(ledger.actions().empty());
}

TEST_CASE("ledger D14: promoteThrough at or past the wreck's tick plays it, once; before it, nothing")
{
    EventLedger ledger;
    ledger.onPredicted(100, t::view({t::wreck(100)}), false);
    ledger.promoteThrough(99);
    CHECK(ledger.actions().empty());
    ledger.promoteThrough(100);
    CHECK(t::kinds(ledger) == t::Kinds{t::Play});
    CHECK_FALSE(ledger.tentativeWreckTick(1).has_value());
    ledger.promoteThrough(110);
    ledger.onPredicted(100, t::view({t::wreck(100)}), false);
    CHECK(ledger.actions().size() == 1);
    // Played, so the server's confirmation only confirms it.
    ledger.clearActions();
    ledger.onConfirmed(t::view({t::wreck(100)}));
    CHECK(t::kinds(ledger) == t::Kinds{t::Confirm});
}

TEST_CASE("ledger D14: a tentative wreck re-emitted with certainty plays")
{
    EventLedger ledger;
    ledger.onPredicted(100, t::view({t::wreck(100)}), false);
    ledger.beginReplay(98);
    ledger.onPredicted(100, t::view({t::wreck(100)}), true);
    ledger.endReplay();
    CHECK(t::kinds(ledger) == t::Kinds{t::Play});
    CHECK_FALSE(ledger.tentativeWreckTick(1).has_value());
}

TEST_CASE("ledger D14: the server's confirmation of a tentative wreck gives Play, then Confirm")
{
    EventLedger ledger;
    ledger.onPredicted(100, t::view({t::wreck(100)}), false);
    ledger.onConfirmed(t::view({t::wreck(100)}));
    CHECK(t::kinds(ledger) == t::Kinds{t::Play, t::Confirm});
    CHECK_FALSE(ledger.tentativeWreckTick(1).has_value());
    CHECK(ledger.tentativeDropped() == 0);
}

TEST_CASE("ledger D14: a replay that does not re-emit a tentative wreck drops it with no action, and counts it")
{
    EventLedger ledger;
    ledger.onPredicted(100, t::view({t::wreck(100)}), false);
    t::replay(ledger, 98, 105, {});
    CHECK(ledger.actions().empty());
    CHECK(ledger.tentativeDropped() == 1);
    CHECK_FALSE(ledger.tentativeWreckTick(1).has_value());
    CHECK(ledger.size() == 0);
    // Gone, so a later certain emission plays it as a new key.
    ledger.onPredicted(100, t::view({t::wreck(100)}), true);
    CHECK(t::kinds(ledger) == t::Kinds{t::Play});
}

TEST_CASE("ledger D14: a replay that re-emits a tentative wreck uncertainly keeps it tentative")
{
    EventLedger ledger;
    ledger.onPredicted(100, t::view({t::wreck(100)}), false);
    ledger.beginReplay(98);
    ledger.onPredicted(100, t::view({t::wreck(100)}), false);
    ledger.endReplay();
    CHECK(ledger.actions().empty());
    CHECK(ledger.tentativeWreckTick(1) == Tick{100});
}

TEST_CASE("ledger D14: endReplay(b) drops a tentative wreck at b or later too, as it was never shown (N2 is about "
          "shown keys)")
{
    EventLedger ledger;
    ledger.onPredicted(104, t::view({t::wreck(104)}), false);
    ledger.onPredicted(104, t::view({t::bump(104)}), false);
    ledger.clearActions();
    ledger.beginReplay(100);
    ledger.endReplay(102);
    CHECK(ledger.actions().empty()); // the bump at 104 is shown, so it is left for the clock's re-run
    CHECK(ledger.tentativeDropped() == 1);
    CHECK_FALSE(ledger.tentativeWreckTick(1).has_value());
    CHECK(ledger.size() == 1);
}

TEST_CASE("ledger D14: the cancel horizon drops a tentative wreck silently, and counts it")
{
    EventLedger ledger;
    ledger.onPredicted(100, t::view({t::wreck(100)}), false);
    ledger.onPredicted(100, t::view({t::bump(100)}), false);
    ledger.clearActions();
    ledger.cancelUnconfirmedBefore(101);
    CHECK(t::kinds(ledger) == t::Kinds{t::Cancel}); // the bump, which was shown
    CHECK(t::eventsOf(ledger) == std::vector<SimEvent>{t::bump(100)});
    CHECK(ledger.tentativeDropped() == 1);
    CHECK(ledger.size() == 0);
}

TEST_CASE("ledger D14: dropTentativeBefore drops the tentative wrecks before a tick, silently, and nothing else")
{
    EventLedger ledger;
    ledger.onPredicted(100, t::view({t::wreck(100, 1)}), false);
    ledger.onPredicted(101, t::view({t::wreck(101, 2), t::bump(101)}), false);
    ledger.onPredicted(102, t::view({t::wreck(102, 3)}), true);
    ledger.clearActions();
    ledger.dropTentativeBefore(102);
    CHECK(ledger.actions().empty());
    CHECK(ledger.tentativeDropped() == 2);
    CHECK_FALSE(ledger.tentativeWreckTick(1).has_value());
    CHECK_FALSE(ledger.tentativeWreckTick(2).has_value());
    CHECK(ledger.size() == 2); // the bump and the certain wreck
    // A confirmation of a dropped key still plays it.
    ledger.onConfirmed(t::view({t::wreck(100, 1)}));
    CHECK(t::kinds(ledger) == t::Kinds{t::Play, t::Confirm});
}

TEST_CASE("ledger D14: a certain wreck plays at once, and the other kinds ignore certainty")
{
    EventLedger ledger;
    ledger.onPredicted(100, t::view({t::wreck(100)}), true);
    ledger.onPredicted(100, t::view({t::bump(100), t::spawned(100, 7)}), false);
    CHECK(t::kinds(ledger) == t::Kinds{t::Play, t::Play, t::Play});
    CHECK_FALSE(ledger.tentativeWreckTick(1).has_value());
}

TEST_CASE("ledger D14: tentativeWreckTick gives a seat's newest tentative wreck")
{
    EventLedger ledger;
    ledger.onPredicted(100, t::view({t::wreck(100, 4)}), false);
    ledger.onPredicted(130, t::view({t::wreck(130, 4)}), false);
    ledger.onPredicted(120, t::view({t::wreck(120, 5)}), false);
    CHECK(ledger.tentativeWreckTick(4) == Tick{130});
    CHECK(ledger.tentativeWreckTick(5) == Tick{120});
    ledger.promoteThrough(130);
    CHECK_FALSE(ledger.tentativeWreckTick(4).has_value());
}
} // TEST_SUITE("net/client-state")
