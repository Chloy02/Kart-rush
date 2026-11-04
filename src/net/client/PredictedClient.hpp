// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// One player's view of a match: it joins the server, sends the local input every tick and predicts the world ahead of
// the snapshots it receives (net/model/Wire.hpp's contract).
//
// PLACEHOLDER (M1 Task 1b), replaced in Task 21: no prediction yet. It copies the karts of each snapshot and sends one
// input per tick in a temporary byte layout. No test may assert on its behaviour.
#pragma once

#include "net/Clock.hpp"
#include "net/transport/Transport.hpp"
#include "sim/SimTypes.hpp"
#include "sim/WorldState.hpp"
#include "sim/kart/HandlingDef.hpp"
#include "sim/world/ArenaDef.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <cstdint>
#include <functional>
#include <span>

namespace kr::net {

// The local player's input for `tick`, asked once per predicted tick, given the predicted world and the client's seat.
using LocalInputSource = std::function<sim::InputCmd(const sim::WorldState& predicted, uint8_t seat, sim::Tick tick)>;

struct ClientConfig {
    sim::ArenaDef arena = sim::provingGrounds();
    sim::HandlingDef handling{};
};

// Used by one thread, which constructs it, pumps it and reads it: Task 21's simulation builds and queries its physics
// world on that thread (ADR-002).
class PredictedClient {
  public:
    PredictedClient(ClientConfig cfg, Transport& transport, const Clock& clock, LocalInputSource input);
    ~PredictedClient();

    PredictedClient(const PredictedClient&) = delete;
    PredictedClient& operator=(const PredictedClient&) = delete;

    // Receive; send what is due.
    void pump();
    // Whether the server has given this client a seat (Welcome).
    [[nodiscard]] bool joined() const;
    // The seat from Welcome; sim::kNoSeat until then.
    [[nodiscard]] uint8_t seat() const;
    [[nodiscard]] const sim::WorldState& predicted() const;

  private:
    void receive(const TransportEvent& event, int64_t nowUs);
    void onSnapshot(std::span<const uint8_t> bytes, int64_t nowUs);
    void sendHello(int64_t nowUs);
    void sendDueInputs(int64_t nowUs);

    Transport& transport_;
    const Clock& clock_;
    LocalInputSource input_;
    sim::WorldState predicted_;
    bool joined_ = false;
    bool connected_ = false;
    uint8_t seat_ = sim::kNoSeat;
    bool synced_ = false;        // a snapshot has arrived, so there is a tick to send inputs for
    sim::Tick snapshotTick_ = 0; // the newest snapshot's
    int64_t syncUs_ = 0;         // when the first snapshot arrived
    sim::Tick syncTick_ = 0;     // ... and its tick
    sim::Tick nextInputTick_ = 0;
};

} // namespace kr::net
