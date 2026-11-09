// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/tools/MatchAudit.hpp"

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

} // namespace kr::net
