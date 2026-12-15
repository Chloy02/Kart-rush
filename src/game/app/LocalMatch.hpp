// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Practice (spec §3): a MatchServer and the player's PredictedClient in one process, joined by the loopback hub with
// instant links (D20), so that practice runs through the same netcode as an online match. Main-thread owned: construct
// it, pump it and read it on one thread (rule P3). The only other thread is the server's, in real time.
//   real time     a MatchServerThread on a SteadyClock: the server runs its 60 Hz on its own thread, and pump() pumps
//                 the client;
//   virtual time  --fixed-step: a ManualClock moved on one frame per pump, and the server pumped inline before the
//                 client, so that every frame is one tick and a run is reproducible.
// The members follow M1's teardown rules (contract notes): the clocks before the hub and the endpoints, and the client
// last, so that it goes first; the destructor joins the server thread before any member goes.
#pragma once

#include "game/app/FireEdges.hpp"
#include "game/app/LaunchOptions.hpp"
#include "net/Clock.hpp"
#include "net/client/PredictedClient.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "net/transport/Transport.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/tools/BotHook.hpp"

#include <cstdint>
#include <memory>

namespace kr::net {
class MatchServer;
class MatchServerThread;
} // namespace kr::net

namespace kr::game {

struct LocalMatchConfig {
    int karts = 8;            // seat 0 is the player's; seats 1 .. karts - 1 are server-side bots or scripted karts
    bool virtualTime = false; // --fixed-step: a ManualClock moved on one frame per pump, the server pumped inline
    uint64_t matchSeed = 1;
    bool autodrive = false;  // --autodrive: seat 0 is driven by sim::mixedDriverFor, tapping fire every 60 ticks,
                             // and setLocalInput is ignored
    bool combat = true;      // M3: the combat match; false is M1's test range (D1)
    int matchSeconds = 180;  // --match-seconds: the combat match's length (D3)
    bool armedKarts = false; // --armed-karts: the scripted karts tap fire every 90 ticks (D14); else they never fire

    // M4 D13: the opponents in seats 1 .. karts - 1 are bots at botLevel, or with scriptedKarts M3's scripted karts.
    bool scriptedKarts = false;
    sim::BotLevel botLevel = sim::BotLevel::Normal;
    sim::BotFactory botFactory; // empty: bots::botFactory(); a test may wrap it to see the requests (M4 FX1)
};

// matchNumber: 1 for the game's first match, then 2, 3, ... for each play again (D13). It is the match's seed, so each
// new match draws its loot rolls and ties afresh while the first keeps seed 1, which the goldens and smokes record.
[[nodiscard]] LocalMatchConfig matchConfigFrom(const LaunchOptions& o, uint64_t matchNumber = 1);

class LocalMatch {
  public:
    explicit LocalMatch(LocalMatchConfig cfg); // builds the client here; real time: starts the server thread
    ~LocalMatch();                             // stop(), if not yet
    LocalMatch(const LocalMatch&) = delete;
    LocalMatch& operator=(const LocalMatch&) = delete;

    // What the next predicted ticks sample; not with autodrive. levels carries kFireHeld (mapDrive): FireEdges makes
    // the press, hold and release per tick, and a rise of the fire level since the last call is latched until a tick
    // takes it, so a tap shorter than a tick still fires (D24).
    void setLocalInput(sim::InputCmd levels);
    void pump(); // virtual time: on to the next frame's time, pump the server, then the client; real time: the client
    void stop(); // joins the server thread (real time); idempotent
    [[nodiscard]] const net::PredictedClient& client() const;
    [[nodiscard]] int64_t nowUs() const;                        // the clock the client runs on
    [[nodiscard]] uint64_t serverOwnerThreadViolations() const; // valid after stop()
    [[nodiscard]] uint64_t clientOwnerThreadViolations() const; // the client's PhysicsWorld's (review I2a)
    // Virtual time: the server's state, for tests to hold the client against; nullptr in real time, where the server
    // thread owns it. Presentation never reads it (rule P1).
    [[nodiscard]] const sim::WorldState* serverState() const;

  private:
    LocalMatchConfig cfg_;
    net::SteadyClock steadyClock_;
    net::ManualClock manualClock_;
    const net::Clock& clock_; // steadyClock_ in real time, manualClock_ in virtual time
    net::LoopbackHub hub_;
    std::unique_ptr<net::Transport> serverEnd_, clientEnd_;
    std::unique_ptr<net::MatchServerThread> serverThread_; // real time
    std::unique_ptr<net::MatchServer> server_;             // virtual time; on the heap, as it is about 253 KB
    sim::InputCmd localInput_{};
    FireEdges fire_; // this match's: a new LocalMatch starts with fire up
    bool firePressLatched_ = false;
    std::unique_ptr<net::PredictedClient> client_;
    int64_t frames_ = 0; // virtual time: the frames pumped
};

} // namespace kr::game
