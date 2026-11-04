// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The authoritative server of one match: it seats clients, runs the simulation at 60 Hz on its clock, and sends each
// client its share of the protocol (net/model/Wire.hpp's contract).
//
// PLACEHOLDER (M1 Task 1b), replaced in Task 20: just enough of the protocol for the walking skeleton, in a temporary
// byte layout. No test may assert on its behaviour.
#pragma once

#include "net/Clock.hpp"
#include "net/transport/Transport.hpp"
#include "sim/Events.hpp"
#include "sim/SimTypes.hpp"
#include "sim/Simulation.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <array>
#include <cstdint>
#include <span>

namespace kr::net {

struct MatchConfig {
    sim::ArenaDef arena = sim::provingGrounds();
    sim::HandlingDef handling{};
    uint64_t matchSeed = 1;
    uint8_t maxSeats = 8, expectedSeats = 1; // Task 20 implements expectedSeats; the placeholder ignores it
};

// Used by one thread: the one that constructs it, as its Simulation's physics world is built and queried there
// (ADR-002).
class MatchServer {
  public:
    MatchServer(MatchConfig cfg, Transport& transport, const Clock& clock);
    ~MatchServer();

    MatchServer(const MatchServer&) = delete;
    MatchServer& operator=(const MatchServer&) = delete;

    // Receive; run the ticks that are due; send.
    void pump();
    // The next tick to run: the number of ticks run so far.
    [[nodiscard]] sim::Tick tick() const;
    [[nodiscard]] const sim::WorldState& state() const;

  private:
    struct Seat {
        bool occupied = false;
        bool connected = false; // its client is still there to send to
        PeerId peer = 0;
        bool hasInput = false;
        bool inputFresh = false; // newest has not been applied yet
        sim::Tick newestTick = 0;
        sim::InputCmd newest{};
    };

    void receive(const TransportEvent& event, int64_t nowUs);
    void onHello(PeerId peer, std::span<const uint8_t> bytes, int64_t nowUs);
    void onInput(PeerId peer, std::span<const uint8_t> bytes);
    void runTick();
    void sendSnapshot();
    [[nodiscard]] Seat* seatOf(PeerId peer);

    MatchConfig cfg_;
    Transport& transport_;
    const Clock& clock_;
    sim::Simulation sim_;
    sim::EventBuffer events_;
    std::array<Seat, sim::kMaxKarts> seats_{};
    bool started_ = false;
    int64_t startUs_ = 0; // when tick 0 began
};

} // namespace kr::net
