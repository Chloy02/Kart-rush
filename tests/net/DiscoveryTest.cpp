// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M5 Task 5: LAN discovery (D11). The responder answers a 64-byte probe with a 41-byte reply, at most 32 a second; the
// browser probes every second, checks every reply, and forgets a server unseen for 3 s. Rule P11: every socket here is
// on 127.0.0.1, on an ephemeral port, and nothing broadcasts. Time is virtual (nowUs is the test's); only the
// loopback's delivery is waited for, a millisecond at a time.
#include "net/lobby/Discovery.hpp"

#include "core/Rng.hpp"
#include "net/model/Wire.hpp"
#include "net/transport/UdpSocket.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <thread>
#include <vector>

using namespace kr::net;

namespace {

using Bytes = std::vector<uint8_t>;

constexpr int64_t kSecondUs = 1'000'000;

ServerName serverName(std::string_view s)
{
    ServerName name{};
    std::copy_n(s.begin(), std::min(s.size(), name.size()), name.begin());
    return name;
}

std::string_view textOf(const ServerName& n)
{
    return {n.data(), static_cast<std::size_t>(std::find(n.begin(), n.end(), '\0') - n.begin())};
}

DiscoveryStatus sampleStatus()
{
    DiscoveryStatus s;
    s.gamePort = 40'000;
    s.phase = RoomPhase::Countdown;
    s.humans = 3;
    s.maxPlayers = 6;
    s.arenaId = 0;
    s.password = true;
    s.name = serverName("Alice's room");
    return s;
}

void putU16(Bytes& b, std::size_t at, uint16_t v)
{
    b[at] = static_cast<uint8_t>(v);
    b[at + 1] = static_cast<uint8_t>(v >> 8);
}

void putU32(Bytes& b, std::size_t at, uint32_t v)
{
    for (std::size_t i = 0; i < 4; ++i) {
        b[at + i] = static_cast<uint8_t>(v >> (8 * i));
    }
}

uint32_t getU32(const Bytes& b, std::size_t at)
{
    uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        v |= uint32_t{b[at + i]} << (8 * i);
    }
    return v;
}

// D11's probe: "KRLP", the protocol, the nonce, zero padding to 64 B.
Bytes probe(uint32_t nonce)
{
    Bytes b(kProbeBytes, 0);
    std::memcpy(b.data(), "KRLP", 4);
    putU16(b, 4, kProtocolVersion);
    putU32(b, 6, nonce);
    return b;
}

// D11's reply: "KRLR", the protocol, the nonce, the game port, the phase, the humans, the max players, the arena id,
// the password flag and the server's name: 41 B.
Bytes reply(uint32_t nonce, const DiscoveryStatus& s)
{
    Bytes b(kReplyBytes, 0);
    std::memcpy(b.data(), "KRLR", 4);
    putU16(b, 4, kProtocolVersion);
    putU32(b, 6, nonce);
    putU16(b, 10, s.gamePort);
    b[12] = static_cast<uint8_t>(s.phase);
    b[13] = s.humans;
    b[14] = s.maxPlayers;
    b[15] = s.arenaId;
    b[16] = s.password ? 1 : 0;
    std::copy(s.name.begin(), s.name.end(), b.begin() + 17);
    return b;
}

// Pumps until `done`, waiting a millisecond between tries, for at most a second: loopback delivery is near-instant,
// but not promised.
bool pumpUntil(const std::function<void()>& pump, const std::function<bool()>& done)
{
    for (int i = 0; i < 1000; ++i) {
        pump();
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

// The next datagram on `socket` (a buffer one byte larger than any valid one), within a second.
std::optional<Bytes> receiveSoon(UdpSocket& socket, NetAddress& from)
{
    std::array<uint8_t, kProbeBytes + 1> buffer{};
    std::optional<Bytes> got;
    pumpUntil([] {},
              [&] {
                  if (const std::optional<std::size_t> size = socket.receive(buffer, from)) {
                      got = Bytes(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(*size));
                  }
                  return got.has_value();
              });
    return got;
}

std::vector<Bytes> drainSocket(UdpSocket& socket)
{
    std::vector<Bytes> got;
    std::array<uint8_t, kProbeBytes + 1> buffer{};
    NetAddress from;
    while (const std::optional<std::size_t> size = socket.receive(buffer, from)) {
        got.emplace_back(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(*size));
    }
    return got;
}

void mutate(Bytes& bytes, kr::core::Rng& rng)
{
    switch (rng.nextBelow(4)) {
    case 0: // truncated, never to nothing: an empty datagram is not a datagram to wait for
        bytes.resize(1 + rng.nextBelow(static_cast<uint32_t>(bytes.size())));
        break;
    case 1:
        bytes[rng.nextBelow(static_cast<uint32_t>(bytes.size()))] = static_cast<uint8_t>(rng.nextU32());
        break;
    case 2:
        bytes.push_back(static_cast<uint8_t>(rng.nextU32()));
        break;
    default:
        for (uint32_t flips = 1 + rng.nextBelow(4); flips > 0; --flips) {
            bytes[rng.nextBelow(static_cast<uint32_t>(bytes.size()))] ^= static_cast<uint8_t>(1u << rng.nextBelow(8));
        }
    }
}

// A fake responder on 127.0.0.1:0, and a browser probing it; the fake has read the browser's first probe.
struct FakeServer {
    std::unique_ptr<UdpSocket> socket = UdpSocket::open(loopbackAddress(0));
    std::unique_ptr<DiscoveryBrowser> browser;
    NetAddress browserAddress;
    uint32_t nonce = 0;

    FakeServer()
    {
        REQUIRE(socket != nullptr);
        browser = DiscoveryBrowser::open(socket->local());
        REQUIRE(browser != nullptr);
        browser->pump(0);
        const std::optional<Bytes> got = receiveSoon(*socket, browserAddress);
        REQUIRE(got.has_value());
        REQUIRE(got->size() == kProbeBytes);
        CHECK(std::memcmp(got->data(), "KRLP", 4) == 0);
        CHECK((*got)[4] == static_cast<uint8_t>(kProtocolVersion));
        CHECK((*got)[5] == static_cast<uint8_t>(kProtocolVersion >> 8));
        CHECK(std::all_of(got->begin() + 10, got->end(), [](uint8_t b) { return b == 0; }));
        nonce = getU32(*got, 6);
    }
    void sends(const Bytes& datagram) { REQUIRE(socket->sendTo(browserAddress, datagram)); }
    // Pumps the browser at nowUs 0 until it has judged `count` replies in all.
    void browserJudged(uint32_t count)
    {
        REQUIRE(pumpUntil([&] { browser->pump(0); }, [&] { return browser->replies() + browser->refused() >= count; }));
        CHECK(browser->replies() + browser->refused() == count);
    }
};

} // namespace

TEST_SUITE("net/discovery") {
TEST_CASE("a browser probing a responder's port lists one server, with the status and the game port")
{
    const std::unique_ptr<DiscoveryResponder> responder = DiscoveryResponder::open(loopbackAddress(0));
    REQUIRE(responder != nullptr);
    CHECK(responder->local().loopback());
    CHECK(responder->local().port != 0);
    const std::unique_ptr<DiscoveryBrowser> browser = DiscoveryBrowser::open(responder->local());
    REQUIRE(browser != nullptr);

    const DiscoveryStatus status = sampleStatus();
    REQUIRE(pumpUntil(
        [&] {
            browser->pump(0);
            responder->pump(status, 0);
        },
        [&] { return !browser->servers(0).empty(); }));
    const std::vector<DiscoveredServer> servers = browser->servers(0);
    REQUIRE(servers.size() == 1);
    CHECK(servers[0].game == loopbackAddress(40'000)); // the sender's IP, with the reply's game port
    CHECK(servers[0].seenUs == 0);
    const DiscoveryStatus& got = servers[0].status;
    CHECK(got.gamePort == 40'000);
    CHECK(got.phase == RoomPhase::Countdown);
    CHECK(got.humans == 3);
    CHECK(got.maxPlayers == 6);
    CHECK(got.arenaId == 0);
    CHECK(got.password);
    CHECK(textOf(got.name) == "Alice's room");
    CHECK(responder->replies() == 1);
    CHECK(responder->refused() == 0);
}

TEST_CASE("the browser probes once a second, and forgets a server unseen for 3 s")
{
    auto responder = DiscoveryResponder::open(loopbackAddress(0));
    REQUIRE(responder != nullptr);
    const std::unique_ptr<DiscoveryBrowser> browser = DiscoveryBrowser::open(responder->local());
    REQUIRE(browser != nullptr);
    const DiscoveryStatus status = sampleStatus();
    const auto both = [&](int64_t nowUs) {
        return [&, nowUs] {
            browser->pump(nowUs);
            responder->pump(status, nowUs);
        };
    };

    REQUIRE(pumpUntil(both(0), [&] { return responder->replies() == 1 && !browser->servers(0).empty(); }));
    // Within the second, no second probe.
    for (int i = 0; i < 20; ++i) {
        both(kSecondUs - 1)();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(responder->replies() == 1);

    // A second later, a new probe, and the server is seen again.
    REQUIRE(pumpUntil(both(kSecondUs), [&] {
        const std::vector<DiscoveredServer> s = browser->servers(kSecondUs);
        return s.size() == 1 && s[0].seenUs == kSecondUs;
    }));
    CHECK(responder->replies() == 2);

    // The server goes; the browser keeps probing, and forgets it 3 s after it last answered.
    responder.reset();
    browser->pump(2 * kSecondUs);
    browser->pump(3 * kSecondUs);
    CHECK(browser->servers(4 * kSecondUs - 1).size() == 1);
    CHECK(browser->servers(4 * kSecondUs).empty());
    browser->pump(4 * kSecondUs);
    CHECK(browser->servers(4 * kSecondUs).empty());
}

TEST_CASE("the responder answers only a well-formed 64-byte probe, and its reply is no larger than the probe")
{
    const std::unique_ptr<DiscoveryResponder> responder = DiscoveryResponder::open(loopbackAddress(0));
    REQUIRE(responder != nullptr);
    const std::unique_ptr<UdpSocket> prober = UdpSocket::open(loopbackAddress(0));
    REQUIRE(prober != nullptr);

    Bytes shortProbe = probe(7);
    shortProbe.pop_back();
    Bytes longProbe = probe(7);
    longProbe.push_back(0);
    Bytes badMagic = probe(7);
    badMagic[3] = 'R';
    REQUIRE(prober->sendTo(responder->local(), shortProbe));
    REQUIRE(prober->sendTo(responder->local(), longProbe));
    REQUIRE(prober->sendTo(responder->local(), badMagic));
    REQUIRE(prober->sendTo(responder->local(), probe(0xCAFE'F00D)));
    REQUIRE(pumpUntil([&] { responder->pump(sampleStatus(), 0); },
                      [&] { return responder->replies() + responder->refused() == 4; }));
    CHECK(responder->refused() == 3);
    CHECK(responder->replies() == 1);

    NetAddress from;
    const std::optional<Bytes> got = receiveSoon(*prober, from);
    REQUIRE(got.has_value());
    CHECK(from == responder->local());
    CHECK(got->size() == kReplyBytes);
    CHECK(got->size() <= kProbeBytes); // no amplification
    CHECK(*got == reply(0xCAFE'F00D, sampleStatus()));
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(drainSocket(*prober).empty()); // nothing for the three bad probes
}

TEST_CASE("200 probes in one second get at most 32 replies, and the rest are refused")
{
    const std::unique_ptr<DiscoveryResponder> responder = DiscoveryResponder::open(loopbackAddress(0));
    REQUIRE(responder != nullptr);
    const std::unique_ptr<UdpSocket> prober = UdpSocket::open(loopbackAddress(0));
    REQUIRE(prober != nullptr);
    for (uint32_t i = 0; i < 200; ++i) {
        REQUIRE(prober->sendTo(responder->local(), probe(i)));
    }
    int64_t now = 0;
    REQUIRE(pumpUntil([&] { responder->pump(sampleStatus(), now += 1'000); }, // stays inside one second
                      [&] { return responder->replies() + responder->refused() == 200; }));
    CHECK(responder->replies() == 32);
    CHECK(responder->refused() == 168);
    REQUIRE(pumpUntil([] {}, [&] { return drainSocket(*prober).size() == 32; }));

    // A second after the first replies, the budget is back.
    REQUIRE(prober->sendTo(responder->local(), probe(1'000)));
    REQUIRE(pumpUntil([&] { responder->pump(sampleStatus(), now + kSecondUs); },
                      [&] { return responder->replies() == 33; }));
}

TEST_CASE("the browser refuses a reply with a wrong size, magic, protocol, nonce or range, and cleans the name")
{
    FakeServer fake;
    DiscoveryStatus good = sampleStatus();
    const auto with = [&](auto change) {
        DiscoveryStatus s = good;
        change(s);
        return reply(fake.nonce, s);
    };
    std::vector<Bytes> bad;
    bad.push_back(reply(fake.nonce + 1, good)); // a reply to another probe
    Bytes b = reply(fake.nonce, good);
    b[0] = 'X';
    bad.push_back(b);
    b = reply(fake.nonce, good);
    b.pop_back();
    bad.push_back(b);
    b = reply(fake.nonce, good);
    b.push_back(0);
    bad.push_back(b);
    b = reply(fake.nonce, good);
    b[4] ^= 1; // another protocol
    bad.push_back(b);
    b = reply(fake.nonce, good);
    b[12] = 3; // no such phase
    bad.push_back(b);
    b = reply(fake.nonce, good);
    b[16] = 2; // a boolean of 2
    bad.push_back(b);
    bad.push_back(with([](DiscoveryStatus& s) { s.maxPlayers = 0; }));
    bad.push_back(with([](DiscoveryStatus& s) { s.maxPlayers = 9; }));
    bad.push_back(with([](DiscoveryStatus& s) { s.humans = 9; }));
    bad.push_back(with([](DiscoveryStatus& s) { s.arenaId = 255; }));
    bad.push_back(with([](DiscoveryStatus& s) { s.gamePort = 0; }));
    for (const Bytes& datagram : bad) {
        fake.sends(datagram);
    }
    good.name = serverName("\x01"
                           "bad\x7F");
    good.name[6] = '\x02'; // after the NUL: dropped
    fake.sends(reply(fake.nonce, good));
    fake.browserJudged(static_cast<uint32_t>(bad.size()) + 1);
    CHECK(fake.browser->refused() == bad.size());
    CHECK(fake.browser->replies() == 1);

    const std::vector<DiscoveredServer> servers = fake.browser->servers(0);
    REQUIRE(servers.size() == 1);
    CHECK(servers[0].game == NetAddress{fake.socket->local().hostBe, 40'000});
    CHECK(textOf(servers[0].status.name) == "?bad?");
    CHECK(std::all_of(servers[0].status.name.begin() + 5, servers[0].status.name.end(),
                      [](char c) { return c == '\0'; }));
}

TEST_CASE("the browser keeps at most 64 servers")
{
    FakeServer fake;
    DiscoveryStatus s = sampleStatus();
    for (uint16_t i = 0; i < 70; ++i) {
        s.gamePort = static_cast<uint16_t>(1'000 + i);
        fake.sends(reply(fake.nonce, s));
    }
    fake.browserJudged(70);
    CHECK(fake.browser->servers(0).size() == 64);
    CHECK(fake.browser->refused() == 6);
    // A known server is still refreshed when the list is full.
    s.gamePort = 1'000;
    s.humans = 5;
    fake.sends(reply(fake.nonce, s));
    fake.browserJudged(71);
    CHECK(fake.browser->servers(0).front().status.humans == 5);
}

TEST_CASE("P11: a test cannot broadcast a probe, nor bind discovery to every interface")
{
    CHECK(DiscoveryBrowser::open(broadcastAddress(kDiscoveryPort)) == nullptr);
    CHECK(DiscoveryResponder::open(anyAddress(0)) == nullptr);
}

TEST_CASE("fuzz: 20,000 mutated probes and replies never crash, and each is answered, refused or kept")
{
    kr::core::Rng rng(0xD15C0, 7);

    // The responder: 10,000 mutated probes, in batches the socket's buffer holds.
    const std::unique_ptr<DiscoveryResponder> responder = DiscoveryResponder::open(loopbackAddress(0));
    REQUIRE(responder != nullptr);
    const std::unique_ptr<UdpSocket> prober = UdpSocket::open(loopbackAddress(0));
    REQUIRE(prober != nullptr);
    uint32_t sent = 0;
    int64_t now = 0;
    for (int batch = 0; batch < 100; ++batch) {
        for (int i = 0; i < 100; ++i, ++sent) {
            Bytes datagram = probe(rng.nextU32());
            mutate(datagram, rng);
            REQUIRE(prober->sendTo(responder->local(), datagram));
        }
        // A second per pump, so the reply budget is back for each batch and the probes reach the checks.
        REQUIRE(pumpUntil([&] { responder->pump(sampleStatus(), now += kSecondUs); },
                          [&] { return responder->replies() + responder->refused() == sent; }));
        for (const Bytes& r : drainSocket(*prober)) {
            CHECK(r.size() == kReplyBytes);
        }
    }
    CHECK(responder->refused() > 3'000);
    CHECK(responder->replies() > 1'000);

    // The browser: 10,000 mutated replies to its probe.
    FakeServer fake;
    uint32_t judged = 0;
    for (int batch = 0; batch < 100; ++batch) {
        for (int i = 0; i < 100; ++i, ++judged) {
            Bytes datagram = reply(fake.nonce, sampleStatus());
            mutate(datagram, rng);
            fake.sends(datagram);
        }
        fake.browserJudged(judged);
    }
    const std::vector<DiscoveredServer> servers = fake.browser->servers(0);
    CHECK(servers.size() <= 64);
    for (const DiscoveredServer& s : servers) {
        CHECK(s.status.maxPlayers >= 1);
        CHECK(s.status.maxPlayers <= 8);
        CHECK(s.status.humans <= 8);
        CHECK(std::all_of(s.status.name.begin(), s.status.name.end(),
                          [](char c) { return c == '\0' || (c >= 0x20 && c <= 0x7E); }));
    }
    CHECK(fake.browser->refused() > 5'000);
    MESSAGE("fuzz: responder " << responder->replies() << " replies, " << responder->refused() << " refused; browser "
                               << fake.browser->replies() << " kept, " << fake.browser->refused() << " refused");
}
} // TEST_SUITE("net/discovery")
