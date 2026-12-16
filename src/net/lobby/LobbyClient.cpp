// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/lobby/LobbyClient.hpp"

#include "core/BuildFingerprint.hpp"
#include "core/Log.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace kr::net {

namespace {

[[nodiscard]] std::string_view reasonText(RejectReason reason)
{
    switch (reason) {
    case RejectReason::MatchFull:
        return "the match is full";
    case RejectReason::VersionMismatch:
        return "the server runs another version of the game";
    case RejectReason::BadPassword:
        return "wrong password";
    case RejectReason::LobbyFull:
        return "the server is full";
    case RejectReason::Kicked:
        return "kicked by the server";
    }
    return "refused by the server"; // unreachable: the decoder accepts only the reasons above
}

// Cuts `text` to the field, NUL-padded.
template <std::size_t N> std::array<char, N> field(std::string_view text)
{
    std::array<char, N> out{};
    std::copy_n(text.begin(), std::min(text.size(), N), out.begin());
    return out;
}

} // namespace

LobbyClient::LobbyClient(Transport& transport, LobbyClientConfig cfg, const Clock& clock)
    : transport_(transport), cfg_(std::move(cfg)), clock_(clock), match_(transport)
{
}

LobbyClient::~LobbyClient() = default;

void LobbyClient::pump()
{
    TransportEvent event;
    while (transport_.poll(event)) {
        switch (event.type) {
        case TransportEventType::Connected:
            if (!connected_ && state_ == State::Connecting) {
                connected_ = true;
                Join join;
                join.buildFingerprint = core::kBuildFingerprint;
                join.name = field<kNameBytes>(cfg_.name);
                join.password = field<kPasswordBytes>(cfg_.password);
                join.look = cfg_.look;
                std::array<uint8_t, kMaxPacketPayload> buffer{};
                sendReliable(std::span(buffer).first(encode(join, buffer)));
            }
            break;
        case TransportEventType::Disconnected:
            if (state_ == State::Match) {
                match_.push(event); // the match's client learns its link is gone
            }
            close(connected_ ? "lost connection" : "could not connect to the server");
            break;
        case TransportEventType::Received:
            onPacket(event);
            break;
        }
    }
    transport_.flush();
}

void LobbyClient::onPacket(const TransportEvent& event)
{
    const std::span<const uint8_t> bytes = event.packet.view();
    const std::optional<MessageType> type = peekType(bytes);
    if (!type) {
        ++malformed_;
        return;
    }
    // The match's messages (Reject aside) are the match client's to judge; outside a match they are late, and dropped.
    if (!isLobbyMessage(*type) && *type != MessageType::Reject) {
        if (state_ == State::Match) {
            match_.push(event);
        }
        return;
    }
    if (event.packet.channel != Channel::Reliable) {
        ++malformed_;
        return;
    }
    // Each message is decoded whatever the state, so a malformed one always counts; a well-formed one the state does
    // not expect (or one the server never sends) counts too, and changes nothing.
    bool used = false;
    switch (*type) {
    case MessageType::LobbyState: {
        LobbyState m;
        if (decode(bytes, m) && state_ != State::Closed) {
            lobby_ = m;
            if (state_ == State::Connecting) {
                state_ = State::Lobby;
            }
            used = true;
        }
        break;
    }
    case MessageType::StartMatch: {
        StartMatch m;
        if (decode(bytes, m) && state_ == State::Lobby) {
            start_ = m;
            state_ = State::Match;
            match_.clear();
            TransportEvent connected;
            connected.type = TransportEventType::Connected;
            connected.packet.peer = 0;
            match_.push(connected); // the match's client says Hello on it
            used = true;
        }
        break;
    }
    case MessageType::ReturnToLobby: {
        ReturnToLobbyMsg m;
        if (decode(bytes, m) && state_ == State::Match) {
            start_.reset();
            match_.clear();
            state_ = State::Lobby;
            used = true;
        }
        break;
    }
    case MessageType::Reject: {
        Reject m;
        if (decode(bytes, m) && state_ != State::Closed) {
            if (state_ == State::Match && m.reason == RejectReason::MatchFull) {
                // D6, review I1: the room gave our seat to a bot, as our Hello came after its deadline. We sit this
                // match out in the lobby, still a member, and play the next; the owner drops its match client, as at
                // ReturnToLobby.
                start_.reset();
                match_.clear();
                state_ = State::Lobby;
            } else {
                if (state_ == State::Match) {
                    match_.push(event);
                }
                close(reasonText(m.reason));
            }
            used = true;
        }
        break;
    }
    default: // Join, Ready and Settings go only the other way
        break;
    }
    if (!used) {
        ++malformed_;
    }
}

void LobbyClient::close(std::string_view reason)
{
    if (state_ == State::Closed) {
        return;
    }
    state_ = State::Closed;
    closedReason_ = reason;
    start_.reset();
    KR_LOG_INFO("lobby: closed: %.*s", static_cast<int>(reason.size()), reason.data());
}

void LobbyClient::sendReliable(std::span<const uint8_t> bytes)
{
    static_cast<void>(transport_.send(0, Channel::Reliable, bytes));
}

LobbyClient::State LobbyClient::state() const
{
    return state_;
}

std::string_view LobbyClient::closedReason() const
{
    return closedReason_;
}

const std::optional<LobbyState>& LobbyClient::lobby() const
{
    return lobby_;
}

void LobbyClient::setReady(bool ready)
{
    if (state_ != State::Lobby) {
        return;
    }
    std::array<uint8_t, kMaxPacketPayload> buffer{};
    sendReliable(std::span(buffer).first(encode(ReadyMsg{ready}, buffer)));
}

bool LobbyClient::setSettings(const LobbySettings& s)
{
    if (state_ != State::Lobby || !lobby_ || lobby_->phase != RoomPhase::Lobby || !lobby_->slots[lobby_->you].host) {
        return false;
    }
    std::array<uint8_t, kMaxPacketPayload> buffer{};
    const std::span<const uint8_t> bytes = std::span(buffer).first(encode(SettingsMsg{s}, buffer));
    SettingsMsg check;
    if (!decode(bytes, check)) {
        return false; // out of range: the server would refuse it
    }
    sendReliable(bytes);
    return true;
}

std::optional<StartMatch> LobbyClient::takeStart()
{
    return std::exchange(start_, std::nullopt);
}

Transport& LobbyClient::matchTransport()
{
    return match_;
}

uint32_t LobbyClient::malformedPackets() const
{
    return malformed_;
}

} // namespace kr::net
