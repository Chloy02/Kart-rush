// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M5 D14 (Task 6): the wreck hold, end to end. A predicted wreck is shown only once it is certain (every occupied
// seat's input from the reconciled snapshot through its tick is known; the client's own only while its server-reported
// lead is >= 2, review I3) or the server has confirmed it. Until then presented() and renderPose() hold the kart as it
// was at the start of its wreck tick (review I4). A real MatchServer and real PredictedClients on the loopback hub, in
// virtual time, pumped every millisecond. The wrecks are staged with a Spike Ring, which kills what it touches.
#include "core/MathUtil.hpp"
#include "core/Pose.hpp"
#include "core/Quat.hpp"
#include "core/Vec3.hpp"
#include "net/Clock.hpp"
#include "net/client/EventLedger.hpp"
#include "net/client/PredictedClient.hpp"
#include "net/client/StateHistory.hpp"
#include "net/server/MatchServer.hpp"
#include "net/tools/MatchAudit.hpp"
#include "net/tools/MatchHarness.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "net/transport/Transport.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/StateCodec.hpp"
#include "sim/Step.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/kart/KartState.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/match/Weapons.hpp"
#include "sim/world/PhysicsWorld.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <doctest/doctest.h>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

using namespace kr::net;
using kr::sim::EventKind;
using kr::sim::InputCmd;
using kr::sim::SimEvent;
using kr::sim::Tick;
using kr::sim::WorldState;

namespace {

constexpr int64_t kMs = 1000;
constexpr uint8_t kVictim = 0;    // a server seat that never moves
constexpr uint8_t kAttacker = 1;  // spiked at kStageTick
constexpr Tick kStageTick = 90;   // the server's world is staged just before this tick runs
constexpr float kRamGap = 7.0f;   // m from the attacker's centre to the victim's
constexpr float kRamSpeed = 6.0f; // m/s, the attacker's at the staging
constexpr Tick kNever = 1u << 30; // a brake tick that never comes

[[nodiscard]] kr::sim::MatchRules combatRules()
{
    kr::sim::MatchRules r;
    r.combat = true;
    return r;
}

[[nodiscard]] LinkConditions oneWay(uint32_t latencyUs, uint64_t seed)
{
    LinkConditions c;
    c.latencyUs = latencyUs;
    c.seed = seed;
    return c;
}

// The attacker spiked and driving along +x at `speed`, `gap` metres short of the victim, which stands across its path,
// on the open site's clear ground away from the spawns.
void stageRam(WorldState& w, float gap, float speed)
{
    const kr::sim::HandlingDef h{};
    const kr::core::Vec3 at{kr::sim::proving::kOpenX - 10.0f, kr::sim::rideHeight(h), -30.0f};
    kr::sim::placeKart(w.karts[kAttacker], h, at, kr::core::kHalfPi, speed);
    kr::sim::KartState& a = w.karts[kAttacker];
    a.weapon = static_cast<uint8_t>(kr::sim::WeaponKind::SpikeRing);
    a.ammo = 0;
    a.weaponCooldown = 360; // spikeActive for 6 s
    kr::sim::placeKart(w.karts[kVictim], h, at + kr::core::Vec3{gap, 0.0f, 0.0f}, 0.0f, 0.0f);
}

// Full throttle from the staging until brakeAt, then full brake.
[[nodiscard]] InputCmd ramInput(Tick t, Tick brakeAt)
{
    InputCmd c;
    if (t >= kStageTick) {
        c.throttle = static_cast<int8_t>(t < brakeAt ? 127 : -127);
    }
    return c;
}

[[nodiscard]] InputCmd still(const WorldState& /*w*/, uint8_t /*seat*/, Tick /*t*/)
{
    return {};
}

// Whether the staged ram wrecks the victim when the attacker brakes at brakeAt: the server's world (three karts at
// their spawns, the staging, quantised on even ticks) with no network in between.
[[nodiscard]] bool rammedOffline(Tick brakeAt)
{
    const kr::sim::HandlingDef h{};
    kr::sim::Simulation sim(kr::sim::provingGrounds(), h, 1, combatRules());
    for (uint8_t seat = 0; seat < 3; ++seat) {
        kr::sim::placeAtSpawn(sim.state().karts[seat], h, sim.physics()->spawns()[seat]);
    }
    kr::sim::EventBuffer events;
    for (Tick t = 0; t < kStageTick + 150; ++t) {
        if (t == kStageTick) {
            stageRam(sim.state(), kRamGap, kRamSpeed);
        }
        if (t % kr::sim::kQuantizeEveryTicks == 0) {
            static_cast<void>(sim.quantizeNow());
        }
        std::array<InputCmd, kr::sim::kMaxKarts> inputs{};
        inputs[kAttacker] = ramInput(t, brakeAt);
        events.clear();
        sim.advance(inputs, events);
        for (const SimEvent& e : events.view()) {
            if (e.kind == EventKind::KartWrecked) {
                return true;
            }
        }
    }
    return false;
}

// The latest brake tick at which the ram misses, offline: a near miss for the network runs to start from. The handling
// decides it, so it is searched for rather than written down.
[[nodiscard]] Tick latestMissingBrake()
{
    Tick miss = kStageTick, hit = kStageTick + 120;
    REQUIRE_FALSE(rammedOffline(miss));
    REQUIRE(rammedOffline(hit));
    while (hit - miss > 1) {
        const Tick mid = miss + (hit - miss) / 2;
        (rammedOffline(mid) ? hit : miss) = mid;
    }
    return miss;
}

// A client's up-link that holds each packet extraUs longer than its link once extraUs is set: a delay spike, after
// which the client's inputs reach the server late until its clock has caught up. With dark set, its down-link loses
// every packet.
class DelayedUp final : public Transport {
  public:
    DelayedUp(Transport& under, const Clock& clock) : under_(under), clock_(clock) {}
    int64_t extraUs = 0;
    bool dark = false;

    bool send(PeerId peer, Channel channel, std::span<const uint8_t> payload) override
    {
        if (extraUs == 0 && queue_.empty()) {
            return under_.send(peer, channel, payload);
        }
        queue_.push_back({clock_.nowUs() + extraUs, peer, channel, {payload.begin(), payload.end()}});
        return true;
    }
    bool poll(TransportEvent& out) override
    {
        release();
        while (under_.poll(out)) {
            if (!dark || out.type != TransportEventType::Received) {
                return true;
            }
        }
        return false;
    }
    void disconnect(PeerId peer) override { under_.disconnect(peer); }
    void flush() override
    {
        release();
        under_.flush();
    }

  private:
    struct Held {
        int64_t dueUs;
        PeerId peer;
        Channel channel;
        std::vector<uint8_t> bytes;
    };
    void release()
    {
        while (!queue_.empty() && queue_.front().dueUs <= clock_.nowUs()) {
            static_cast<void>(under_.send(queue_.front().peer, queue_.front().channel, queue_.front().bytes));
            queue_.pop_front();
        }
    }

    Transport& under_;
    const Clock& clock_;
    std::deque<Held> queue_;
};

// One client and everything it showed.
struct Watched {
    std::unique_ptr<Transport> link;
    std::unique_ptr<DelayedUp> up; // between the client and its link
    std::unique_ptr<PredictedClient> client;
    std::vector<LedgerAction> actions;
    std::vector<int> actionPump;
    std::map<Tick, int> firstRunPump; // the pump in which each tick was first stepped

    [[nodiscard]] int pumpOf(LedgerActionKind kind, const SimEvent& e) const
    {
        for (size_t i = 0; i < actions.size(); ++i) {
            if (actions[i].kind == kind && actions[i].event == e) {
                return actionPump[i];
            }
        }
        return -1;
    }
    [[nodiscard]] int wreckActions(LedgerActionKind kind) const
    {
        return static_cast<int>(std::ranges::count_if(actions, [kind](const LedgerAction& a) {
            return a.kind == kind && a.event.kind == EventKind::KartWrecked;
        }));
    }
};

// A combat match: the server on the heap (it is large), server seats with brains, and clients that join in order.
struct HoldRig {
    ManualClock clock;
    LoopbackHub hub{clock};
    std::unique_ptr<Transport> serverEnd = hub.listen();
    std::unique_ptr<MatchServer> server;
    std::vector<std::unique_ptr<Watched>> clients;
    std::vector<SimEvent> serverEvents;
    std::vector<ServerTickRecord> records;
    std::function<void(WorldState&)> stage; // run once, just before the server runs kStageTick
    int pumps = 0;

    explicit HoldRig(uint8_t seats)
    {
        MatchConfig cfg;
        cfg.rules = combatRules();
        cfg.expectedSeats = seats;
        server = std::make_unique<MatchServer>(cfg, *serverEnd, clock);
        server->setTickObserver([this](const ServerTickRecord& r, std::span<const SimEvent> events) {
            records.push_back(r);
            serverEvents.insert(serverEvents.end(), events.begin(), events.end());
        });
    }

    Watched& join(uint32_t oneWayUs, LocalInputSource input)
    {
        auto w = std::make_unique<Watched>();
        const uint64_t seed = 100 + 2 * clients.size();
        w->link = hub.connect(oneWay(oneWayUs, seed), oneWay(oneWayUs, seed + 1));
        w->up = std::make_unique<DelayedUp>(*w->link, clock);
        ClientConfig cc;
        cc.rules = combatRules();
        w->client = std::make_unique<PredictedClient>(cc, *w->up, clock, std::move(input));
        Watched* raw = w.get();
        w->client->setTickLog([this, raw](const TickLogEntry& e) {
            if (e.pass == 0) {
                raw->firstRunPump.try_emplace(e.tick, pumps);
            }
        });
        clients.push_back(std::move(w));
        return *raw;
    }

    void pump(const std::function<void()>& after)
    {
        if (stage && server->started() && server->tick() == kStageTick) {
            stage(const_cast<WorldState&>(server->state())); // a world the test plays, between pumps
            stage = {};
        }
        clock.advanceUs(kMs);
        ++pumps;
        server->pump();
        for (const auto& w : clients) {
            w->client->pump();
            for (const LedgerAction& a : w->client->ledger().actions()) {
                w->actions.push_back(a);
                w->actionPump.push_back(pumps);
            }
        }
        if (after) {
            after();
        }
    }
    void run(int64_t us, const std::function<void()>& after = {})
    {
        for (int64_t t = 0; t < us; t += kMs) {
            pump(after);
        }
    }

    [[nodiscard]] std::vector<SimEvent> serverWrecks() const
    {
        std::vector<SimEvent> out;
        std::ranges::copy_if(serverEvents, std::back_inserter(out),
                             [](const SimEvent& e) { return e.kind == EventKind::KartWrecked; });
        return out;
    }
};

[[nodiscard]] bool samePose(const kr::core::Pose& a, const kr::core::Pose& b)
{
    return a.position == b.position && a.rotation.x == b.rotation.x && a.rotation.y == b.rotation.y &&
           a.rotation.z == b.rotation.z && a.rotation.w == b.rotation.w;
}

// After every pump: while `seat` has a tentative wreck, presented() holds it driving, as it was at the start of the
// wreck's tick, and renderPose gives that held pose at every alpha (I4); every other seat, and every seat when nothing
// is held, is the prediction. Returns whether the seat was held.
bool checkHold(const PredictedClient& c, uint8_t seat)
{
    const std::optional<Tick> tick = c.ledger().tentativeWreckTick(seat);
    if (!tick) {
        CHECK(kr::sim::hashWorld(c.presented()) == kr::sim::hashWorld(c.predicted()));
        return false;
    }
    const kr::sim::KartState& held = c.presented().karts[seat];
    CHECK(held.life == kr::sim::LifeState::Driving);
    CHECK(held.health > 0);
    const kr::core::Pose pose{held.position, kr::core::normalized(held.orientation)};
    for (const float alpha : {0.0f, 0.3f, 0.5f, 1.0f}) {
        CAPTURE(alpha);
        CHECK(samePose(c.renderPose(seat, alpha), pose));
    }
    for (uint8_t other = 0; other < kr::sim::kMaxKarts; ++other) {
        if (other != seat) {
            CHECK(std::memcmp(&c.presented().karts[other], &c.predicted().karts[other], sizeof(kr::sim::KartState)) ==
                  0);
        }
    }
    return true;
}

// The client's shown wrecks are the server's: none is cancelled, and each one played is one the server had.
void checkShownAreServers(const HoldRig& rig, const Watched& w)
{
    CHECK(w.wreckActions(LedgerActionKind::Cancel) == 0);
    const std::vector<SimEvent> server = rig.serverWrecks();
    for (const LedgerAction& a : w.actions) {
        if (a.kind == LedgerActionKind::Play && a.event.kind == EventKind::KartWrecked) {
            CAPTURE(a.event.tick);
            CHECK(std::ranges::find(server, a.event) != server.end());
        }
    }
}

} // namespace

TEST_SUITE("net/wreck-hold") {
TEST_CASE("D14: a remote seat's input guessed wrong predicts a wreck the server never has: held, never played or "
          "cancelled, then dropped")
{
    // The attacker is another client, on a fast link, that brakes just short of the victim. The observer, 100 ms each
    // way, only learns of the brake some 12 ticks after it predicts them, and guesses the throttle held meanwhile.
    // Which brake tick misses by a hair is the handling's business, so the case starts from the offline near miss and
    // walks back until the observer is fooled.
    const Tick latest = latestMissingBrake();
    bool found = false;
    for (Tick brakeAt = latest; brakeAt + 8 > latest && !found; --brakeAt) {
        CAPTURE(brakeAt);
        HoldRig rig(3);
        rig.server->setSeatBrain(kVictim, still);
        static_cast<void>(
            rig.join(10'000, [brakeAt](const WorldState&, uint8_t, Tick t) { return ramInput(t, brakeAt); }));
        Watched& observer = rig.join(100'000, still);
        rig.stage = [](WorldState& w) { stageRam(w, kRamGap, kRamSpeed); };
        int heldPumps = 0;
        rig.run(4'000'000, [&] {
            if (observer.client->synced()) {
                heldPumps += checkHold(*observer.client, kVictim) ? 1 : 0;
            }
        });
        REQUIRE(observer.client->synced());
        checkShownAreServers(rig, observer);
        if (!rig.serverWrecks().empty() || observer.client->stats().tentativeWrecksDropped == 0) {
            continue; // the server rammed, or the observer was never fooled: not this brake tick
        }
        found = true;
        MESSAGE("brake at " << brakeAt << " (offline near miss " << latest << "): held for " << heldPumps << " pumps, "
                            << observer.client->stats().tentativeWrecksDropped << " dropped");
        CHECK(observer.wreckActions(LedgerActionKind::Play) == 0);
        CHECK(observer.client->stats().tentativeWrecksDropped == 1);
        CHECK(heldPumps > 0);
        CHECK(observer.client->ledger().tentativeDropped() == observer.client->stats().tentativeWrecksDropped);
    }
    CHECK(found);
}

TEST_CASE("M6: a held wreck stays held once its tick has left the 64-tick history, while nothing settles it")
{
    // The first case's ram, but the attacker never brakes. The moment the observer holds the wreck, its down-link goes
    // dark: no relay makes it certain and no snapshot drops it, while the history moves on past its tick.
    HoldRig rig(3);
    rig.server->setSeatBrain(kVictim, still);
    static_cast<void>(rig.join(10'000, [](const WorldState&, uint8_t, Tick t) { return ramInput(t, kNever); }));
    Watched& observer = rig.join(100'000, still);
    rig.stage = [](WorldState& w) { stageRam(w, kRamGap, kRamSpeed); };
    std::optional<Tick> wreckTick;
    int heldPastHistory = 0;
    rig.run(4'000'000, [&] {
        PredictedClient& c = *observer.client;
        if (!wreckTick && c.synced()) {
            wreckTick = c.ledger().tentativeWreckTick(kVictim);
            observer.up->dark = wreckTick.has_value();
        }
        // Until the ledger forgets it, kHistoryTicks + kLedgerForgetMarginTicks after it.
        if (wreckTick && c.predictedTick() < *wreckTick + 120) {
            CHECK(checkHold(c, kVictim));
            heldPastHistory += c.predictedTick() > *wreckTick + static_cast<Tick>(kHistoryTicks) ? 1 : 0;
        }
    });
    REQUIRE(wreckTick.has_value());
    CHECK(heldPastHistory > 0);
    CHECK(observer.wreckActions(LedgerActionKind::Play) == 0);
}

TEST_CASE("D14: a wreck whose every input is known (attacker and victim both server seats, planned 12 ticks ahead) "
          "plays in the pump that first steps its tick")
{
    HoldRig rig(3);
    rig.server->setSeatBrain(kVictim, still);
    rig.server->setSeatBrain(kAttacker, [](const WorldState&, uint8_t, Tick t) { return ramInput(t, kNever); });
    Watched& c = rig.join(10'000, still);
    rig.stage = [](WorldState& w) { stageRam(w, kRamGap, kRamSpeed); };
    rig.run(4'000'000, [&] {
        if (c.client->synced()) {
            static_cast<void>(checkHold(*c.client, kVictim));
        }
    });
    const std::vector<SimEvent> wrecks = rig.serverWrecks();
    REQUIRE(wrecks.size() == 1);
    const SimEvent& wreck = wrecks.front();
    CHECK(wreck.seatA == kVictim);
    CHECK(wreck.seatB == kAttacker);
    // The client's own input counts only while it arrives early enough (I3), which a 10 ms link gives.
    for (const ClientLinkStats& s : rig.server->linkStats()) {
        CHECK(s.lastLead >= 2);
    }
    const int played = c.pumpOf(LedgerActionKind::Play, wreck);
    REQUIRE(played > 0);
    REQUIRE(c.firstRunPump.contains(wreck.tick));
    CHECK(played == c.firstRunPump.at(wreck.tick));
    CHECK(c.pumpOf(LedgerActionKind::Confirm, wreck) > played); // shown before the server said so
    checkShownAreServers(rig, c);
    CHECK(c.client->stats().tentativeWrecksDropped == 0);
}

TEST_CASE("D14 I3: the client's own input reaches the server late, so the server repeats its levels: the wreck that "
          "input predicts stays tentative, is never played and cancelled, and the server's wreck is what is shown")
{
    // The client is the attacker, at rest with a full Stinger 5 m behind a victim on 1 health, and fires on tick
    // pressAt: the first round is a hit on that very tick. A delay spike on its up-link 30 ticks earlier makes its
    // inputs late at the server, so the server's lead reports drop below 2 first; then the press arrives after its
    // tick, the server repeats the levels there and merges the press into a later tick. The client's predicted wreck on
    // pressAt is never the server's.
    bool found = false;
    for (Tick pressAt = kStageTick + 60; pressAt < kStageTick + 64 && !found; ++pressAt) {
        CAPTURE(pressAt);
        HoldRig rig(2);
        rig.server->setSeatBrain(kVictim, still);
        Watched& c = rig.join(10'000, [pressAt](const WorldState&, uint8_t, Tick t) {
            InputCmd cmd;
            cmd.buttons = t == pressAt ? kr::sim::kFireHeld | kr::sim::kFirePressed
                                       : (t == pressAt + 1 ? kr::sim::kFireReleased : uint8_t{0});
            cmd.charge = static_cast<uint8_t>(t == pressAt + 1 ? 1 : 0);
            return cmd;
        });
        rig.stage = [](WorldState& w) {
            stageRam(w, 5.0f, 0.0f);
            w.karts[kAttacker].weapon = static_cast<uint8_t>(kr::sim::WeaponKind::Stinger);
            w.karts[kAttacker].ammo = kr::sim::kStingerRounds; // held, not firing
            w.karts[kAttacker].weaponCooldown = 0;
            w.karts[kVictim].health = 1; // so the first round wrecks
        };
        rig.run(4'000'000, [&] {
            if (rig.server->tick() + 30 == pressAt) {
                c.up->extraUs = 80'000;
            }
            if (c.client->synced()) {
                static_cast<void>(checkHold(*c.client, kVictim));
            }
        });
        checkShownAreServers(rig, c);
        const auto record = std::ranges::find(rig.records, pressAt, &ServerTickRecord::tick);
        REQUIRE(record != rig.records.end());
        const std::vector<SimEvent> wrecks = rig.serverWrecks();
        if (!record->applied[kAttacker].repeated || wrecks.empty() || c.client->stats().tentativeWrecksDropped == 0) {
            continue; // the press was on time after all, or missed
        }
        found = true;
        MESSAGE("press at " << pressAt << ": the server's wreck on tick " << wrecks.front().tick << ", "
                            << c.client->stats().tentativeWrecksDropped << " tentative wrecks dropped");
        CHECK(wrecks.front().tick > pressAt);                        // the server's press came late
        CHECK(c.pumpOf(LedgerActionKind::Play, wrecks.front()) > 0); // the server's wreck is shown, once
        CHECK(c.wreckActions(LedgerActionKind::Play) == 1);
    }
    CHECK(found);
}

TEST_CASE("D14: a 20 s combat match, 4 clients at 150 +- 20 ms with 2% loss: no client shows a wreck it then cancels, "
          "and every server wreck is shown on every client")
{
    MatchRunOptions o; // the default links: 150 +- 20 ms, 2% loss
    o.clients = 4;
    o.serverSeats = 4; // M1's scripted karts: eight armed karts fight enough in 15 s
    o.seconds = 20;
    o.firePressEveryTicks = kGatedFireCadenceTicks;
    o.seed = 1;
    o.rules.combat = true;
    o.rules.matchTicks = 15 * kr::sim::kTickHz; // every wreck has 5 s to be confirmed
    MatchRunDetail detail;
    const MatchRunReport r = runLoopbackMatch(o, &detail);
    const CombatTally server = tallyCombat(detail.audit.serverEvents);
    uint32_t dropped = 0;
    for (const MatchClientDetail& c : detail.clients) {
        dropped += c.stats.tentativeWrecksDropped;
    }
    MESSAGE(server.deaths << " server wrecks; shown " << r.predictedWrecks << " before their confirmation, "
                          << r.cancelledWrecks << " cancelled; " << dropped << " tentative wrecks dropped");
    REQUIRE(r.clientsSynced == 4);
    REQUIRE(server.deaths >= 1);
    CHECK(r.cancelledWrecks == 0);
    for (const MatchClientDetail& c : detail.clients) {
        CAPTURE(static_cast<int>(c.seat));
        CHECK(c.wrecks.cancelled == 0);
        CHECK(c.confirmedWrecks == server.deaths); // a confirmation follows its Play, or is one
    }
}
} // TEST_SUITE("net/wreck-hold")
