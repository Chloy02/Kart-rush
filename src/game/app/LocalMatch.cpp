// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/app/LocalMatch.hpp"

#include "bots/BotFactory.hpp"
#include "core/FpEnv.hpp"
#include "net/model/ArenaIds.hpp"
#include "net/model/OnlineRules.hpp"
#include "net/server/MatchServer.hpp"
#include "net/server/MatchServerThread.hpp"
#include "sim/match/MatchRules.hpp"
#include "sim/tools/ScriptedDriver.hpp"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <optional>
#include <utility>

namespace kr::game {

namespace {

constexpr int64_t kUsPerSecond = 1'000'000;
constexpr uint16_t kArmedFireTicks = 90;     // D14: --armed-karts
constexpr uint16_t kAutodriveFireTicks = 60; // --autodrive's own taps

// The rules both ends run (D1, D3): the server's and the client's simulations must agree on them. They are the online
// rules' (v1's loot, M6 D16), so practice and online play the same game (review I6).
[[nodiscard]] sim::MatchRules rulesFor(const LocalMatchConfig& cfg)
{
    net::StartMatch start;
    start.combat = cfg.combat;
    start.matchTicks = static_cast<uint32_t>(std::max(cfg.matchSeconds, 0)) * sim::kTickHz;
    return net::onlineRules(start);
}

// The server's half: every seat offered, and the clock starting once the player and the opponents are all in.
[[nodiscard]] net::MatchConfig serverConfig(const LocalMatchConfig& cfg)
{
    net::MatchConfig server;
    server.rules = rulesFor(cfg);
    server.arena = sim::arenaDef(cfg.arena);
    server.arenaId = static_cast<uint8_t>(cfg.arena); // with the client's below, or Welcome refuses practice
    server.matchSeed = cfg.matchSeed;
    server.maxSeats = sim::kMaxKarts;
    server.expectedSeats = static_cast<uint8_t>(cfg.karts);
    return server;
}

// Seats 1 .. karts - 1: a server-side scripted kart each (D4), with a fresh driver per seat and per run, herding the
// open site where the spawn grid is (net/tools/MatchHarness.cpp's scriptedBrain). They never fire, the spec's idle
// karts, unless armed (D14). Before the server's first pump.
template <typename Server> void addScriptedKarts(Server& server, int karts, bool armed)
{
    for (int seat = 1; seat < karts; ++seat) {
        const auto s = static_cast<uint8_t>(seat);
        server.setSeatBrain(s, [driver = sim::mixedDriverFor(s, sim::Site::Open, armed ? kArmedFireTicks : 0)](
                                   const sim::WorldState& w, uint8_t brainSeat, sim::Tick planTick) mutable {
            return driver.think(w, brainSeat, planTick);
        });
    }
}

// Seat's bot (M4 D13), made on the thread that sets the match up and before the server's first pump or its thread's
// start (D1). The first bot builds the arena's graph, which every later match reuses (D20).
[[nodiscard]] sim::SeatDriver makeBot(const LocalMatchConfig& cfg, const net::MatchConfig& server, uint8_t seat)
{
    const sim::BotFactory factory = cfg.botFactory ? cfg.botFactory : bots::botFactory();
    // Every seat but the player's; with botSeat0 the player's too.
    const auto botMask = static_cast<uint8_t>(((1u << cfg.karts) - 1u) & (cfg.botSeat0 ? ~0u : ~1u));
    return factory({.arena = &server.arena,
                    .handling = server.handling,
                    .rules = server.rules,
                    .matchSeed = server.matchSeed,
                    .seat = seat,
                    .botMask = botMask,
                    .level = cfg.botLevel});
}

// Seats 1 .. karts - 1: a bot each.
template <typename Server> void addBots(Server& server, const LocalMatchConfig& cfg)
{
    const net::MatchConfig match = serverConfig(cfg);
    for (int seat = 1; seat < cfg.karts; ++seat) {
        server.setSeatBrain(static_cast<uint8_t>(seat), makeBot(cfg, match, static_cast<uint8_t>(seat)));
    }
}

// The opponents: M3's scripted karts with --scripted-karts or --armed-karts (only scripted karts are armed), else bots.
template <typename Server> void addOpponents(Server& server, const LocalMatchConfig& cfg)
{
    if (cfg.scriptedKarts || cfg.armedKarts) {
        addScriptedKarts(server, cfg.karts, cfg.armedKarts);
    } else {
        addBots(server, cfg);
    }
}

} // namespace

LocalMatchConfig matchConfigFrom(const LaunchOptions& o, uint64_t matchNumber)
{
    LocalMatchConfig cfg;
    cfg.matchSeed = matchNumber;
    cfg.karts = o.karts;
    cfg.virtualTime = o.fixedStep;
    cfg.autodrive = o.autodrive;
    cfg.matchSeconds = o.matchSeconds;
    cfg.armedKarts = o.armedKarts;
    cfg.scriptedKarts = o.scriptedKarts;
    cfg.botLevel = o.botLevel;
    cfg.arena = o.arena.value_or(sim::ArenaId::LavaIsle); // v1.1 P0-4; --arena proving-grounds for the handling field
    return cfg;
}

LocalMatchConfig matchConfigFrom(const LaunchOptions& o, const PracticeSetup& setup, KartLook ownLook)
{
    LocalMatchConfig cfg = matchConfigFrom(o);
    cfg.arena = setup.arena;
    cfg.karts = setup.karts;
    cfg.botLevel = setup.level;
    cfg.matchSeconds = setup.matchSeconds;
    cfg.looks[0] = ownLook;
    return cfg;
}

sim::ArenaDef arenaOf(const LocalMatchConfig& cfg)
{
    // StartMatch's decoder takes only ids in ArenaIds, so the arena is there.
    return cfg.online != nullptr ? net::arenaForId(cfg.start.arenaId).value() : sim::arenaDef(cfg.arena);
}

LocalMatch::LocalMatch(LocalMatchConfig cfg)
    : cfg_(cfg), clock_(cfg.online != nullptr ? *cfg.onlineClock
                        : cfg.virtualTime     ? static_cast<const net::Clock&>(manualClock_)
                                              : steadyClock_),
      hub_(clock_), serverEnd_(cfg.online != nullptr ? nullptr : hub_.listen()),
      clientEnd_(cfg.online != nullptr ? nullptr : hub_.connect())
{
    cfg_.karts = std::clamp(cfg_.karts, 1, sim::kMaxKarts);
    // This thread runs netcode: the client always, and the server too in virtual time (ADR-002 rule 4).
    const core::ScopedSimFpState fpState;
    net::ClientConfig clientConfig;
    clientConfig.arena = arenaOf(cfg_);
    clientConfig.arenaId = cfg_.online != nullptr ? cfg_.start.arenaId : static_cast<uint8_t>(cfg_.arena);
    if (cfg_.online != nullptr) {
        // The room's server is elsewhere (M5 D21).
    } else if (cfg_.virtualTime) {
        server_ = std::make_unique<net::MatchServer>(serverConfig(cfg_), *serverEnd_, clock_);
        addOpponents(*server_, cfg_);
    } else {
        serverThread_ = std::make_unique<net::MatchServerThread>(serverConfig(cfg_), *serverEnd_, clock_);
        addOpponents(*serverThread_, cfg_); // the thread moves the bots' brains onto itself at start()
        serverThread_->start();
    }
    clientConfig.rules = cfg_.online != nullptr ? net::onlineRules(cfg_.start) : rulesFor(cfg_); // review I1
    if (cfg_.botSeat0 && cfg_.online == nullptr && !cfg_.scriptedKarts && !cfg_.armedKarts) {
        seat0Bot_ = makeBot(cfg_, serverConfig(cfg_), 0);
    }
    // Built here, on the thread that pumps it (M1's contract notes). In practice it takes seat 0, the lowest free one;
    // online the seat the room reserved. With autodrive its driver is made on the first call, as MatchHarness's
    // scriptedLocalInput does: empty here, so that a copy of the std::function never copies one that has run (a copy
    // forks the LCG).
    client_ = std::make_unique<net::PredictedClient>(
        std::move(clientConfig), cfg_.online != nullptr ? *cfg_.online : *clientEnd_, clock_,
        [this, driver = std::optional<sim::ScriptedDriver>{}](const sim::WorldState& w, uint8_t seat,
                                                              sim::Tick tick) mutable {
            assert(core::simFpStateActive()); // pump() holds the simulation's floating-point state
            if (seat0Bot_) {
                return seat0Bot_(w, seat, tick);
            }
            if (!cfg_.autodrive) {
                return fire_.next(localInput_, std::exchange(firePressLatched_, false)); // once per predicted tick
            }
            if (!driver) {
                driver.emplace(sim::mixedDriverFor(seat, sim::Site::Open, kAutodriveFireTicks));
            }
            return driver->think(w, seat, tick);
        });
}

LocalMatch::~LocalMatch()
{
    stop();
}

void LocalMatch::setLocalInput(sim::InputCmd levels)
{
    const bool rose = (levels.buttons & sim::kFireHeld) != 0 && (localInput_.buttons & sim::kFireHeld) == 0;
    firePressLatched_ = firePressLatched_ || rose;
    localInput_ = levels;
}

void LocalMatch::pump()
{
    // The netcode's arithmetic in the simulation's state, and the caller's (raylib's, the driver's) back after it.
    const core::ScopedSimFpState fpState;
    if (server_ != nullptr) { // virtual time
        ++frames_;
        // Frame k is at k x 1,000,000 / 60 us, computed whole each time, so the steps of 16,666 and 16,667 never drift.
        manualClock_.advanceUs(frames_ * kUsPerSecond / sim::kTickHz - manualClock_.nowUs());
        server_->pump();
    }
    client_->pump();
}

void LocalMatch::stop()
{
    if (serverThread_ != nullptr) {
        serverThread_->stop();
    }
}

const net::PredictedClient& LocalMatch::client() const
{
    return *client_;
}

int64_t LocalMatch::nowUs() const
{
    return clock_.nowUs();
}

uint64_t LocalMatch::serverOwnerThreadViolations() const
{
    if (serverThread_ != nullptr) {
        return serverThread_->ownerThreadViolations();
    }
    return server_ != nullptr ? server_->ownerThreadViolations() : 0;
}

uint64_t LocalMatch::clientOwnerThreadViolations() const
{
    return client_->ownerThreadViolations();
}

const sim::WorldState* LocalMatch::serverState() const
{
    return server_ != nullptr ? &server_->state() : nullptr;
}

} // namespace kr::game
