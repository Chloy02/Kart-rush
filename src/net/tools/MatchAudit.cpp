// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/tools/MatchAudit.hpp"

#include "sim/kart/KartState.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/EntityState.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

namespace kr::net {

namespace {

using ServerTicks = std::map<sim::Tick, const ServerTickRecord*>;
using ClientTicks = std::map<sim::Tick, const TickLogEntry*>;

// The entry logged last for each tick: a replay logs the ticks it runs again, and what it logged stands. Taken in log
// order, not by the pass number, which is 0 again for a tick that a backward resync made the clock run a second time.
ClientTicks lastLogged(const AuditInput::Client& client)
{
    ClientTicks last;
    for (const TickLogEntry& entry : client.ticks) {
        last[entry.tick] = &entry;
    }
    return last;
}

enum class Window : uint8_t { Spurious, Misprediction, Excluded };

// Judges a StateMismatch window: the ticks the client predicted on its way from the snapshot at P to the one at S.
Window judge(const ReconcileRecord& r, const ServerTicks& server, const ClientTicks& client)
{
    if (r.previousSnapshotTick > r.snapshotTick) {
        return Window::Excluded; // not a window: a log that is not what the client writes
    }
    // A seat that joined after P is not in the client's prediction but is in the snapshot at S. A join on P itself is
    // in the snapshot at P, where the window starts, so P is not looked at here.
    for (sim::Tick t = r.previousSnapshotTick + 1; t <= r.snapshotTick; ++t) {
        const auto it = server.find(t);
        if (it == server.end() || it->second->joinedSeats != 0) {
            return Window::Excluded;
        }
    }
    bool sameInputs = true;
    for (sim::Tick t = r.previousSnapshotTick; t < r.snapshotTick; ++t) {
        const auto s = server.find(t);
        const auto c = client.find(t);
        if (s == server.end() || c == client.end()) {
            return Window::Excluded;
        }
        const ServerTickRecord& serverTick = *s->second;
        const TickLogEntry& clientTick = *c->second;
        if (serverTick.occupiedSeats != clientTick.occupiedSeats) {
            return Window::Excluded;
        }
        // The seats the server occupies: the step ignores an empty seat's input, so a difference there changes nothing.
        for (size_t seat = 0; seat < serverTick.applied.size(); ++seat) {
            const bool occupied = ((serverTick.occupiedSeats >> seat) & 1u) != 0;
            if (occupied && serverTick.applied[seat].cmd != clientTick.used[seat]) {
                sameInputs = false;
            }
        }
    }
    // Whatever was seen above, a window with a join or a mask difference returned already: it is not judged at all.
    return sameInputs ? Window::Spurious : Window::Misprediction;
}

[[nodiscard]] std::vector<sim::SimEvent> sortedUniqueUpTo(const std::vector<sim::SimEvent>& events, int64_t lastTick)
{
    std::vector<sim::SimEvent> kept;
    for (const sim::SimEvent& e : events) {
        if (static_cast<int64_t>(e.tick) <= lastTick) {
            kept.push_back(e);
        }
    }
    std::sort(kept.begin(), kept.end());
    kept.erase(std::unique(kept.begin(), kept.end()), kept.end());
    return kept;
}

} // namespace

AuditResult auditMatch(const AuditInput& in)
{
    AuditResult result;
    ServerTicks server;
    for (const ServerTickRecord& record : in.serverTicks) {
        server[record.tick] = &record;
    }

    // Events delivered by now: those at least kEventAuditHorizonTicks before the end. A match shorter than that has no
    // tick to judge, which the negative bound says.
    const int64_t judgedUpTo = int64_t{in.endTick} - int64_t{kEventAuditHorizonTicks};
    const std::vector<sim::SimEvent> serverEvents = sortedUniqueUpTo(in.serverEvents, judgedUpTo);
    result.eventsAgree = true;

    for (const AuditInput::Client& client : in.clients) {
        const ClientTicks last = lastLogged(client);
        for (const ReconcileRecord& r : client.reconciles) {
            if (r.trigger != ReplayTrigger::StateMismatch) {
                continue;
            }
            switch (judge(r, server, last)) {
            case Window::Spurious:
                ++result.spuriousCorrections;
                break;
            case Window::Excluded:
                ++result.excludedWindows;
                break;
            case Window::Misprediction:
                break;
            }
        }
        for (const auto& [tick, entry] : last) {
            const auto guessedOfBrains = static_cast<uint8_t>(entry->guessedSeats & in.serverDrivenSeats);
            result.botGuesses += static_cast<uint32_t>(std::popcount(guessedOfBrains));
        }
        if (sortedUniqueUpTo(client.confirmed, judgedUpTo) != serverEvents) {
            result.eventsAgree = false;
        }
    }
    return result;
}

CombatTally tallyCombat(std::span<const sim::SimEvent> events)
{
    CombatTally t;
    for (const sim::SimEvent& e : events) {
        if (e.kind == sim::EventKind::KartWrecked) {
            ++t.deaths;
            t.kills += e.seatB != sim::kNoSeat ? 1 : 0;
            t.voidDeaths += e.reserved == static_cast<uint8_t>(sim::DamageCause::Void) ? 1 : 0;
        } else if (e.kind == sim::EventKind::LootPicked) {
            ++t.pickups;
        }
    }
    return t;
}

uint16_t weaponsInUse(const sim::WorldState& w)
{
    unsigned used = 0;
    const auto use = [&used](sim::WeaponKind k) { used |= 1u << static_cast<unsigned>(k); };
    for (const sim::KartState& k : w.karts) {
        if (sim::stingerFiring(k)) {
            use(sim::WeaponKind::Stinger);
        }
        if (sim::spikeActive(k)) {
            use(sim::WeaponKind::SpikeRing);
        }
        if (sim::overdriveActive(k)) {
            use(sim::WeaponKind::Overdrive);
        }
    }
    for (uint32_t i = 0; i < w.entityCount && i < w.entities.size(); ++i) {
        switch (w.entities[i].kind) {
        case sim::EntityKind::Rocket:
            use(sim::WeaponKind::TriRockets);
            break;
        case sim::EntityKind::Mine:
            use(sim::WeaponKind::PocketMines);
            break;
        case sim::EntityKind::Shell:
            use(sim::WeaponKind::Boomer);
            break;
        case sim::EntityKind::FrostShot:
            use(sim::WeaponKind::FrostBlaster);
            break;
        case sim::EntityKind::Sentry:
            use(sim::WeaponKind::Sentry);
            break;
        default: // M1's test entities: no weapon's
            break;
        }
    }
    return static_cast<uint16_t>(used);
}

void tallyWrecks(std::span<const LedgerAction> actions, WreckTally& into)
{
    for (size_t i = 0; i < actions.size(); ++i) {
        const LedgerAction& a = actions[i];
        if (a.event.kind != sim::EventKind::KartWrecked) {
            continue;
        }
        const bool serverFirst = i + 1 < actions.size() && actions[i + 1].kind == LedgerActionKind::Confirm &&
                                 actions[i + 1].event == a.event;
        into.predicted += a.kind == LedgerActionKind::Play && !serverFirst ? 1 : 0;
        into.cancelled += a.kind == LedgerActionKind::Cancel ? 1 : 0;
    }
}

bool matchBlocksAgree(const sim::MatchState& a, const sim::MatchState& b, sim::Tick tick)
{
    for (int box = 0; box < sim::kMaxLootBoxes; ++box) {
        if (sim::lootReady(a, box, tick) != sim::lootReady(b, box, tick)) {
            return false;
        }
    }
    return a.seats == b.seats;
}

} // namespace kr::net
