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

#include "game/app/LaunchOptions.hpp"
#include "net/Clock.hpp"
#include "net/client/PredictedClient.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "net/transport/Transport.hpp"
#include "sim/SimTypes.hpp"

#include <cstdint>
#include <memory>

namespace kr::net {
class MatchServer;
class MatchServerThread;
} // namespace kr::net

namespace kr::game {

struct LocalMatchConfig {
    int karts = 8;            // seat 0 is the player's; seats 1 .. karts - 1 are server-side scripted karts (D4)
    bool virtualTime = false; // --fixed-step: a ManualClock moved on one frame per pump, the server pumped inline
    uint64_t matchSeed = 1;
    bool autodrive = false;  // --autodrive: seat 0 is driven by sim::mixedDriverFor, and setLocalInput is ignored
    bool combat = false;     // M3: the combat match (D1); M3 Task 12 turns it on
    int matchSeconds = 180;  // --match-seconds: the combat match's length (D3)
    bool armedKarts = false; // --armed-karts: the scripted karts tap fire every 90 ticks (D14; M3 Task 12)
};

[[nodiscard]] LocalMatchConfig matchConfigFrom(const LaunchOptions& o);

class LocalMatch {
  public:
    explicit LocalMatch(LocalMatchConfig cfg); // builds the client here; real time: starts the server thread
    ~LocalMatch();                             // stop(), if not yet
    LocalMatch(const LocalMatch&) = delete;
    LocalMatch& operator=(const LocalMatch&) = delete;

    void setLocalInput(sim::InputCmd levels); // what the next predicted ticks sample; not with autodrive
    void pump(); // virtual time: on to the next frame's time, pump the server, then the client; real time: the client
    void stop(); // joins the server thread (real time); idempotent
    [[nodiscard]] const net::PredictedClient& client() const;
    [[nodiscard]] int64_t nowUs() const;                        // the clock the client runs on
    [[nodiscard]] uint64_t serverOwnerThreadViolations() const; // valid after stop()
    [[nodiscard]] uint64_t clientOwnerThreadViolations() const; // the client's PhysicsWorld's (review I2a)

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
    std::unique_ptr<net::PredictedClient> client_;
    int64_t frames_ = 0; // virtual time: the frames pumped
};

} // namespace kr::game
