// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/app/LocalMatch.hpp"

#include "core/FpEnv.hpp"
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

// The rules both ends run (D1, D3): the server's and the client's simulations must agree on them.
[[nodiscard]] sim::MatchRules rulesFor(const LocalMatchConfig& cfg)
{
    sim::MatchRules rules;
    rules.combat = cfg.combat;
    rules.matchTicks = static_cast<uint32_t>(std::max(cfg.matchSeconds, 0)) * sim::kTickHz;
    return rules;
}

// The server's half: every seat offered, and the clock starting once the player and the scripted karts are all in.
[[nodiscard]] net::MatchConfig serverConfig(const LocalMatchConfig& cfg)
{
    net::MatchConfig server;
    server.rules = rulesFor(cfg);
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
    return cfg;
}

LocalMatch::LocalMatch(LocalMatchConfig cfg)
    : cfg_(cfg), clock_(cfg.virtualTime ? static_cast<const net::Clock&>(manualClock_) : steadyClock_), hub_(clock_),
      serverEnd_(hub_.listen()), clientEnd_(hub_.connect())
{
    cfg_.karts = std::clamp(cfg_.karts, 1, sim::kMaxKarts);
    // This thread runs netcode: the client always, and the server too in virtual time (ADR-002 rule 4).
    const core::ScopedSimFpState fpState;
    if (cfg_.virtualTime) {
        server_ = std::make_unique<net::MatchServer>(serverConfig(cfg_), *serverEnd_, clock_);
        addScriptedKarts(*server_, cfg_.karts, cfg_.armedKarts);
    } else {
        serverThread_ = std::make_unique<net::MatchServerThread>(serverConfig(cfg_), *serverEnd_, clock_);
        addScriptedKarts(*serverThread_, cfg_.karts, cfg_.armedKarts);
        serverThread_->start();
    }
    // Built here, on the thread that pumps it (M1's contract notes). It takes seat 0, the lowest free one. With
    // autodrive its driver is made on the first call, as MatchHarness's scriptedLocalInput does: empty here, so that a
    // copy of the std::function never copies one that has run (a copy forks the LCG).
    net::ClientConfig clientConfig;
    clientConfig.rules = rulesFor(cfg_);
    client_ = std::make_unique<net::PredictedClient>(
        std::move(clientConfig), *clientEnd_, clock_,
        [this, driver = std::optional<sim::ScriptedDriver>{}](const sim::WorldState& w, uint8_t seat,
                                                              sim::Tick tick) mutable {
            assert(core::simFpStateActive()); // pump() holds the simulation's floating-point state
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
    if (cfg_.virtualTime) {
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
    return serverThread_ != nullptr ? serverThread_->ownerThreadViolations() : server_->ownerThreadViolations();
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
