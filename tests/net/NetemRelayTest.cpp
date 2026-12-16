// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M5 Task 3: the netem relay (D16). The client and the server are plain UdpSockets, and every socket is on 127.0.0.1:0
// (P11). The relay's time is the nowUs each pump is given, so most cases drive it in virtual time and check exact
// holds and seeded fates; one case runs on the wall clock, for about 0.2 s.
#include "net/tools/NetemRelay.hpp"

#include "net/Clock.hpp"
#include "net/transport/LoopbackTransport.hpp"
#include "net/transport/Transport.hpp"
#include "net/transport/UdpSocket.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <memory>
#include <optional>
#include <span>
#include <thread>
#include <vector>

using namespace kr::net;

namespace {

using Datagram = std::vector<uint8_t>;
using Datagrams = std::vector<Datagram>;

constexpr std::size_t kMaxUdpPayload = 65'507; // the largest IPv4 UDP datagram

// Datagram `index`: the index in its first 4 bytes, then a pattern, `size` bytes in all (by default 4 to 1,403 B).
Datagram datagram(uint32_t index, std::size_t size = 0)
{
    Datagram bytes(size != 0 ? size : 4 + (index * 37u) % 1400u);
    for (std::size_t k = 0; k < bytes.size(); ++k) {
        bytes[k] = static_cast<uint8_t>(index * 7u + k);
    }
    std::memcpy(bytes.data(), &index, sizeof index);
    return bytes;
}

uint32_t indexOf(std::span<const uint8_t> bytes)
{
    uint32_t index = 0;
    std::memcpy(&index, bytes.data(), sizeof index);
    return index;
}

Datagrams burst(uint32_t first, uint32_t count)
{
    Datagrams out;
    for (uint32_t i = first; i < first + count; ++i) {
        out.push_back(datagram(i));
    }
    return out;
}

// A client and a server joined through one relay. `back` is the relay's server-side address, which the server learns
// from the first datagram it receives, as a real server would.
struct Rig {
    Rig(LinkConditions up, LinkConditions down)
    {
        client = UdpSocket::open(loopbackAddress(0));
        server = UdpSocket::open(loopbackAddress(0));
        REQUIRE(client != nullptr);
        REQUIRE(server != nullptr);
        relay = NetemRelay::open(server->local(), up, down);
        REQUIRE(relay != nullptr);
    }
    std::unique_ptr<UdpSocket> client, server;
    std::unique_ptr<NetemRelay> relay;
    NetAddress back;
};

NetemRelay::DirectionStats stats(const Rig& rig, bool upward)
{
    return upward ? rig.relay->up() : rig.relay->down();
}

// Sends `datagrams` to the relay from the client (upward) or the server, and pumps it at nowUs until it has taken
// them all: loopback delivery is near-instant, but not promised.
void handOver(Rig& rig, bool upward, const Datagrams& datagrams, int64_t nowUs)
{
    REQUIRE((upward || rig.back.port != 0)); // the server answers only once it has heard from the relay
    const uint64_t target = stats(rig, upward).datagrams + datagrams.size();
    UdpSocket& sender = upward ? *rig.client : *rig.server;
    const NetAddress to = upward ? rig.relay->front() : rig.back;
    for (const Datagram& d : datagrams) {
        REQUIRE(sender.sendTo(to, d));
    }
    for (int i = 0; i < 1000 && stats(rig, upward).datagrams < target; ++i) {
        rig.relay->pump(nowUs);
        if (stats(rig, upward).datagrams < target) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    REQUIRE(stats(rig, upward).datagrams == target);
}

// The next datagram at the far end (the server when upward), waiting up to a second for it. The server learns the
// relay's back address from it; the client checks it came from the relay's front.
std::optional<Datagram> receiveSoon(Rig& rig, bool upward)
{
    UdpSocket& receiver = upward ? *rig.server : *rig.client;
    std::vector<uint8_t> buffer(kMaxUdpPayload); // every datagram fits, so a clipped one shows as a short one
    NetAddress from;
    for (int i = 0; i < 1000; ++i) {
        if (const std::optional<std::size_t> size = receiver.receive(buffer, from)) {
            if (upward) {
                rig.back = from;
            } else {
                CHECK(from == rig.relay->front());
            }
            return Datagram(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(*size));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return std::nullopt;
}

// Sends `datagrams` across a link without latency, and returns what reached the far end in arrival order: every
// datagram the relay did not lose.
Datagrams cross(Rig& rig, bool upward, const Datagrams& datagrams)
{
    const uint64_t lostBefore = stats(rig, upward).lost;
    handOver(rig, upward, datagrams, 0);
    const uint64_t delivered = datagrams.size() - (stats(rig, upward).lost - lostBefore);
    Datagrams arrived;
    while (arrived.size() < delivered) {
        std::optional<Datagram> d = receiveSoon(rig, upward);
        REQUIRE(d.has_value());
        arrived.push_back(*std::move(d));
    }
    return arrived;
}

// Outside a CHECK, so that a REQUIRE in cross() ends the case.
void crossesWhole(Rig& rig, bool upward, const Datagrams& datagrams)
{
    const Datagrams arrived = cross(rig, upward, datagrams);
    CHECK(arrived == datagrams);
}

// The indices of datagrams 0 .. count - 1 that the relay lost, sent in bursts of 20 so that no socket buffer fills.
std::vector<uint32_t> relayLost(Rig& rig, bool upward, uint32_t count)
{
    std::vector<bool> seen(count);
    for (uint32_t first = 0; first < count; first += 20) {
        for (const Datagram& d : cross(rig, upward, burst(first, std::min(20u, count - first)))) {
            CHECK(d == datagram(indexOf(d)));
            seen[indexOf(d)] = true;
        }
    }
    std::vector<uint32_t> lost;
    for (uint32_t i = 0; i < count; ++i) {
        if (!seen[i]) {
            lost.push_back(i);
        }
    }
    return lost;
}

// The same, over a LoopbackHub link on an unreliable channel: the rule D16 copies.
std::vector<uint32_t> hubLost(LinkConditions up, LinkConditions down, bool upward, uint32_t count)
{
    const ManualClock clock;
    LoopbackHub hub(clock);
    const std::unique_ptr<Transport> server = hub.listen();
    const std::unique_ptr<Transport> client = hub.connect(up, down);
    Transport& sender = upward ? *client : *server;
    Transport& receiver = upward ? *server : *client;
    for (uint32_t i = 0; i < count; ++i) {
        std::array<uint8_t, sizeof i> bytes{};
        std::memcpy(bytes.data(), &i, sizeof i);
        REQUIRE(sender.send(upward ? 0 : 1, Channel::Snapshots, bytes));
    }
    std::vector<bool> seen(count);
    TransportEvent event;
    while (receiver.poll(event)) {
        if (event.type == TransportEventType::Received) {
            seen[indexOf(event.packet.view())] = true;
        }
    }
    std::vector<uint32_t> lost;
    for (uint32_t i = 0; i < count; ++i) {
        if (!seen[i]) {
            lost.push_back(i);
        }
    }
    return lost;
}

uint64_t bytesOf(uint32_t count)
{
    uint64_t bytes = 0;
    for (uint32_t i = 0; i < count; ++i) {
        bytes += datagram(i).size();
    }
    return bytes;
}

} // namespace

TEST_SUITE("net/netem-relay") {
TEST_CASE("unimpaired, 1,000 datagrams cross whole and in order both ways, and each is counted")
{
    Rig rig({}, {});
    for (uint32_t first = 0; first < 1000; first += 20) {
        const Datagrams up = burst(first, 20);
        crossesWhole(rig, true, up);
        const Datagrams down = burst(first, 20);
        crossesWhole(rig, false, down);
    }
    for (const bool upward : {true, false}) {
        CAPTURE(upward);
        const NetemRelay::DirectionStats s = stats(rig, upward);
        CHECK(s.datagrams == 1000);
        CHECK(s.bytes == bytesOf(1000));
        CHECK(s.lost == 0);
        CHECK(s.wireBytes() == s.bytes + 1000 * 28);
    }

    // The largest UDP datagram crosses whole: the relay clips nothing.
    const Datagrams big{datagram(5000, kMaxUdpPayload)};
    crossesWhole(rig, true, big);
    crossesWhole(rig, false, big);

    // Only the client (the first to send) and the server are relayed: a stranger's datagrams, sent first, go nowhere
    // and are not counted. If they were relayed, they would arrive before the ones below.
    const std::unique_ptr<UdpSocket> stranger = UdpSocket::open(loopbackAddress(0));
    REQUIRE(stranger != nullptr);
    REQUIRE(stranger->sendTo(rig.relay->front(), datagram(6000)));
    REQUIRE(stranger->sendTo(rig.back, datagram(6001)));
    const Datagrams up{datagram(7000)}, down{datagram(7001)};
    crossesWhole(rig, true, up);
    crossesWhole(rig, false, down);
    CHECK(rig.relay->up().datagrams == 1002);
    CHECK(rig.relay->down().datagrams == 1002);

    // The relay lives on 127.0.0.1, so it reaches only a loopback server.
    CHECK(NetemRelay::open(anyAddress(47831), {}, {}) == nullptr);
}

TEST_CASE("a datagram is held for its direction's latency, and sent when it falls due")
{
    Rig rig({75'000, 0, 0, 1}, {50'000, 0, 0, 1});
    std::vector<uint8_t> buffer(kMaxUdpPayload);
    NetAddress from;
    const int64_t t0 = 1'000'000;

    handOver(rig, true, {datagram(1)}, t0);
    rig.relay->pump(t0 + 74'999);
    // A datagram the relay sent would already be waiting: loopback delivers within the send.
    CHECK_FALSE(rig.server->receive(buffer, from).has_value());
    rig.relay->pump(t0 + 75'000);
    CHECK(receiveSoon(rig, true) == datagram(1));

    handOver(rig, false, {datagram(2)}, t0 + 100'000);
    rig.relay->pump(t0 + 149'999);
    CHECK_FALSE(rig.client->receive(buffer, from).has_value());
    rig.relay->pump(t0 + 150'000);
    CHECK(receiveSoon(rig, false) == datagram(2));
}

TEST_CASE("on the wall clock at 75 ms, every datagram arrives at least 75 ms after it was sent")
{
    const SteadyClock clock;
    Rig rig({75'000, 0, 0, 1}, {});
    constexpr uint32_t kCount = 40;
    constexpr int64_t kGapUs = 2'000;
    std::vector<int64_t> sentUs(kCount);
    std::vector<int64_t> delaysUs;
    std::vector<uint8_t> buffer(kMaxUdpPayload);
    NetAddress from;
    const int64_t startUs = clock.nowUs();
    uint32_t next = 0;
    while (delaysUs.size() < kCount && clock.nowUs() - startUs < 2'000'000) {
        if (next < kCount && clock.nowUs() - startUs >= next * kGapUs) {
            sentUs[next] = clock.nowUs();
            REQUIRE(rig.client->sendTo(rig.relay->front(), datagram(next)));
            ++next;
        }
        rig.relay->pump(clock.nowUs());
        while (const std::optional<std::size_t> size = rig.server->receive(buffer, from)) {
            delaysUs.push_back(clock.nowUs() - sentUs[indexOf(std::span(buffer).first(*size))]);
        }
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    REQUIRE(delaysUs.size() == kCount);
    const auto [shortest, longest] = std::ranges::minmax_element(delaysUs);
    CHECK(*shortest >= 75'000);
    MESSAGE("75 ms on the wall clock: delays " << *shortest << " to " << *longest
                                               << " us (the upper bound is reported, never gated: it depends on load)");
}

TEST_CASE("at 2% loss, 5,000 datagrams each way lose 60 to 140: the ones LoopbackHub loses with that seed")
{
    const LinkConditions up{0, 0, 20, 41};
    const LinkConditions down{0, 0, 20, 42};
    Rig rig(up, down);
    const std::vector<uint32_t> lostUp = relayLost(rig, true, 5000);
    const std::vector<uint32_t> lostDown = relayLost(rig, false, 5000);
    CHECK(lostUp.size() >= 60);
    CHECK(lostUp.size() <= 140);
    CHECK(lostDown.size() >= 60);
    CHECK(lostDown.size() <= 140);
    CHECK(lostUp != lostDown);

    // Counted as sent, the lost ones included.
    CHECK(rig.relay->up().datagrams == 5000);
    CHECK(rig.relay->up().bytes == bytesOf(5000));
    CHECK(rig.relay->up().lost == lostUp.size());
    CHECK(rig.relay->down().datagrams == 5000);
    CHECK(rig.relay->down().bytes == bytesOf(5000));
    CHECK(rig.relay->down().lost == lostDown.size());

    // LoopbackHub's rule exactly, each direction on its own stream; and a second relay with the seeds loses the same.
    const std::vector<uint32_t> hubUp = hubLost(up, down, true, 5000);
    const std::vector<uint32_t> hubDown = hubLost(up, down, false, 5000);
    CHECK(lostUp == hubUp);
    CHECK(lostDown == hubDown);
    Rig again(up, down);
    const std::vector<uint32_t> againUp = relayLost(again, true, 5000);
    const std::vector<uint32_t> againDown = relayLost(again, false, 5000);
    CHECK(againUp == lostUp);
    CHECK(againDown == lostDown);
}

TEST_CASE("±10 ms of jitter reorders datagrams, and none arrives sooner than the latency less the jitter")
{
    Rig rig({75'000, 10'000, 0, 7}, {});
    constexpr uint32_t kCount = 200;
    constexpr int64_t kGapUs = 1'000;
    constexpr int64_t kStepUs = 100;
    std::vector<int64_t> sentUs(kCount);
    std::vector<int64_t> delaysUs(kCount, -1);
    std::vector<uint32_t> order;
    std::vector<uint8_t> buffer(kMaxUdpPayload);
    NetAddress from;
    uint32_t next = 0;
    for (int64_t now = 0; order.size() < kCount && now < kCount * kGapUs + 200'000; now += kStepUs) {
        if (next < kCount && now >= next * kGapUs) {
            sentUs[next] = now;
            handOver(rig, true, {datagram(next)}, now);
            ++next;
        }
        rig.relay->pump(now);
        while (const std::optional<std::size_t> size = rig.server->receive(buffer, from)) {
            const uint32_t index = indexOf(std::span(buffer).first(*size));
            delaysUs[index] = now - sentUs[index];
            order.push_back(index);
        }
    }
    REQUIRE(order.size() == kCount);
    CHECK_FALSE(std::ranges::is_sorted(order));
    const auto [shortest, longest] = std::ranges::minmax_element(delaysUs);
    CHECK(*shortest >= 65'000);
    MESSAGE("75 ± 10 ms in virtual time: delays " << *shortest << " to " << *longest << " us");
}
} // TEST_SUITE("net/netem-relay")
