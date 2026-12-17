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
//   online        M5: the room's server is elsewhere (a HostedRoom's thread, or another machine), and pump() pumps
//                 the client only, on the lobby's match transport and clock (LocalMatchConfig::online).
// The members follow M1's teardown rules (contract notes): the clocks before the hub and the endpoints, and the client
// last, so that it goes first; the destructor joins the server thread before any member goes.
#pragma once

#include "game/app/FireEdges.hpp"
#include "game/app/LaunchOptions.hpp"
#include "game/app/PracticeSetup.hpp"
#include "game/save/Cosmetics.hpp"
#include "net/Clock.hpp"
#include "net/client/PredictedClient.hpp"
#include "net/model/Wire.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "net/transport/Transport.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/tools/BotHook.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/Arenas.hpp"

#include <array>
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
    // v1.1, the title's attract match: seat 0 is a bot at botLevel too, made here and run by the client, and
    // setLocalInput is ignored. Not with scripted karts, autodrive or online.
    bool botSeat0 = false;

    // M5 D21, online: no server here. The client is built on *online (the LobbyClient's matchTransport()) and
    // *onlineClock, with StartMatch's arena, its id (the Welcome check, D5) and onlineRules(start) (review I1); the
    // fields above but autodrive are unused.
    net::Transport* online = nullptr;
    const net::Clock* onlineClock = nullptr;
    net::StartMatch start{};

    // M6. Practice's arena: it goes on both MatchConfig and ClientConfig, with its id, so the Welcome check takes it;
    // and practice's rules are net::onlineRules' too (v1's: D16, review I6). Online the arena is StartMatch's instead.
    // Each seat's look, by seat: seat 0's the profile's, the bots' the default; a look from the network goes through
    // clampLook before it indexes the catalogue.
    sim::ArenaId arena = sim::ArenaId::ProvingGrounds;
    std::array<KartLook, sim::kMaxKarts> looks{};
};

// matchNumber: 1 for the game's first match, then 2, 3, ... for each play again (D13). It is the match's seed, so each
// new match draws its loot rolls and ties afresh while the first keeps seed 1, which the goldens and smokes record.
// M6: --arena sets the arena (v1.1 P0-4: Lava Isle without it; Proving Grounds before).
[[nodiscard]] LocalMatchConfig matchConfigFrom(const LaunchOptions& o, uint64_t matchNumber = 1);
// M6: the title's practice: the setup's arena, kart count, bot level and length over the launch options, and ownLook
// (the profile's, clamped by the caller) in seat 0; the bots keep the default look (D23).
[[nodiscard]] LocalMatchConfig matchConfigFrom(const LaunchOptions& o, const PracticeSetup& setup, KartLook ownLook);
// The match's arena: StartMatch's online, else cfg.arena's.
[[nodiscard]] sim::ArenaDef arenaOf(const LocalMatchConfig& cfg);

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
    [[nodiscard]] uint64_t serverOwnerThreadViolations() const; // valid after stop(); 0 online (no server here)
    [[nodiscard]] uint64_t clientOwnerThreadViolations() const; // the client's PhysicsWorld's (review I2a)
    // Virtual time: the server's state, for tests to hold the client against; nullptr in real time, where the server
    // thread owns it, and online, where there is no server here. Presentation never reads it (rule P1).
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
    FireEdges fire_;           // this match's: a new LocalMatch starts with fire up
    sim::SeatDriver seat0Bot_; // botSeat0's
    bool firePressLatched_ = false;
    std::unique_ptr<net::PredictedClient> client_;
    int64_t frames_ = 0; // virtual time: the frames pumped
};

} // namespace kr::game
