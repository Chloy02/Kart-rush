// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The client side of the lobby (M5 D4). It sends Join on Connected, keeps the newest LobbyState, and routes the match's
// messages to matchTransport(), on which its owner builds a PredictedClient for each match. One thread.
#pragma once

#include "net/Clock.hpp"
#include "net/model/Wire.hpp"
#include "net/transport/SubTransport.hpp"
#include "net/transport/Transport.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace kr::net {

struct LobbyClientConfig {
    std::string name, password; // the server sanitises the name; the password is at most kPasswordBytes
    KartLookBytes look{};       // M6 D17: sent in Join; the roster shows it to everyone
};

class LobbyClient {
  public:
    LobbyClient(Transport& transport, LobbyClientConfig cfg, const Clock& clock);
    ~LobbyClient();

    LobbyClient(const LobbyClient&) = delete;
    LobbyClient& operator=(const LobbyClient&) = delete;

    void pump(); // drains the transport; flushes
    enum class State : uint8_t { Connecting, Lobby, Match, Closed };
    [[nodiscard]] State state() const;
    // Closed for good: a Reject (its reason; in a match the match's client gets the Reject too), or Disconnected
    // ("lost connection", or "could not connect to the server" when Connected never came: ENet's failed connect). A
    // MatchFull in a match is not final: the room gave the seat to a bot, so state() goes back to Lobby, as at
    // ReturnToLobby, and the member plays the next match (D6).
    [[nodiscard]] std::string_view
    closedReason() const; // "wrong password", "the server is full", "lost connection", ...
    [[nodiscard]] const std::optional<LobbyState>& lobby() const;
    void setReady(bool ready);
    bool setSettings(const LobbySettings& s); // host, in the lobby phase only; false (nothing sent) otherwise
    // Once per match: the owner builds its PredictedClient on matchTransport() now, with this arena and these rules
    // (onlineRules).
    [[nodiscard]] std::optional<StartMatch> takeStart();
    // A SubTransport. StartMatch queues a Connected{peer 0} on it, so the PredictedClient says Hello; ReturnToLobby
    // clears it, and state() goes back to Lobby: the owner destroys its PredictedClient then.
    [[nodiscard]] Transport& matchTransport();
    [[nodiscard]] uint32_t malformedPackets() const;

  private:
    void onPacket(const TransportEvent& event);
    void close(std::string_view reason);
    void sendReliable(std::span<const uint8_t> bytes);

    Transport& transport_;
    LobbyClientConfig cfg_;
    const Clock& clock_;
    SubTransport match_;
    std::optional<LobbyState> lobby_;
    std::optional<StartMatch> start_;
    State state_ = State::Connecting;
    std::string_view closedReason_;
    bool connected_ = false; // the transport said Connected: a Disconnected after it is a lost connection
    uint32_t malformed_ = 0;
};

} // namespace kr::net
