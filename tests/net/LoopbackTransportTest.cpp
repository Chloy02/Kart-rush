// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The loopback transport's link conditions (Task 6): latency, jitter and loss drawn from a seeded stream, the three
// channels' delivery rules, the size limit, and the byte accounting the bandwidth budgets read. Everything runs in
// virtual time on a ManualClock, so every figure here is exactly reproducible; only the thread case uses real threads.
#include "net/transport/LoopbackTransport.hpp"

#include "net/Clock.hpp"
#include "net/transport/Transport.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <memory>
#include <numeric>
#include <thread>
#include <utility>
#include <vector>

using namespace kr::net;

namespace {

constexpr uint32_t kOneWayUs = 75'000; // ADR-005's 150 ms profile: 75 ms each way ...
constexpr uint32_t kJitterUs = 10'000; // ... ± 10 ms

// The bulk cases send 100,000 packets. Under the sanitizers (a slow Debug build) the loss case covers one channel, and
// keeps the full count its 98% ± 0.2% bound needs, and the thread case sends a fifth as many.
#ifdef KR_SANITIZE
constexpr std::array kLossChannels = {Channel::Snapshots};
constexpr uint32_t kThreadPackets = 20'000;
#else
constexpr std::array kLossChannels = {Channel::Inputs, Channel::Snapshots};
constexpr uint32_t kThreadPackets = 100'000;
#endif

LinkConditions conditions(uint32_t latencyUs, uint32_t jitterUs = 0, uint16_t lossPerMille = 0, uint64_t seed = 1)
{
    return LinkConditions{latencyUs, jitterUs, lossPerMille, seed};
}

// A payload of `size` bytes (at least four) that starts with `index`, little-endian.
std::vector<uint8_t> numbered(uint32_t index, std::size_t size = sizeof(uint32_t))
{
    std::vector<uint8_t> bytes(std::max(size, sizeof(uint32_t)), 0xA5);
    for (std::size_t i = 0; i < sizeof(uint32_t); ++i) {
        bytes[i] = static_cast<uint8_t>(index >> (8 * i));
    }
    return bytes;
}

uint32_t indexOf(const Packet& packet)
{
    const auto bytes = packet.view();
    REQUIRE(bytes.size() >= sizeof(uint32_t));
    uint32_t index = 0;
    for (std::size_t i = 0; i < sizeof(uint32_t); ++i) {
        index |= static_cast<uint32_t>(bytes[i]) << (8 * i);
    }
    return index;
}

// The next event on `end`, which must have one due.
TransportEvent nextEvent(Transport& end)
{
    TransportEvent event;
    REQUIRE(end.poll(event));
    return event;
}

// Whether anything is due on `end`; consumes it.
bool anythingDue(Transport& end)
{
    TransportEvent event;
    return end.poll(event);
}

// The indices of the packets due on `end`, in the order poll() hands them over. Connect and disconnect events are
// skipped.
std::vector<uint32_t> drain(Transport& end)
{
    std::vector<uint32_t> indices;
    TransportEvent event;
    while (end.poll(event)) {
        if (event.type == TransportEventType::Received) {
            indices.push_back(indexOf(event.packet));
        }
    }
    return indices;
}

// A client joined to a server over one link, on a clock the test moves. The clock is declared first so it outlives
// the endpoints, whose destructors read it.
struct Pair {
    ManualClock clock;
    LoopbackHub hub{clock};
    std::unique_ptr<Transport> server = hub.listen();
    std::unique_ptr<Transport> client;

    Pair(const LinkConditions& up, const LinkConditions& down) : client(hub.connect(up, down)) {}

    // Moves the clock on by `us` and takes both ends' Connected events, which must be due by then.
    void settle(int64_t us)
    {
        clock.advanceUs(us);
        CHECK(nextEvent(*server).type == TransportEventType::Connected);
        CHECK(nextEvent(*client).type == TransportEventType::Connected);
    }
};

// The packets, in poll order, that reach the server when the client sends `count` numbered packets on `channel`
// through `up`, all at one instant, and the clock then runs far beyond any delay used here.
std::vector<uint32_t> arrivals(const LinkConditions& up, Channel channel, uint32_t count)
{
    Pair pair(up, conditions(0));
    for (uint32_t i = 0; i < count; ++i) {
        REQUIRE(pair.client->send(0, channel, numbered(i)));
    }
    pair.clock.advanceUs(1'000'000);
    return drain(*pair.server);
}

std::vector<uint32_t> sorted(std::vector<uint32_t> values)
{
    std::ranges::sort(values);
    return values;
}

} // namespace

TEST_SUITE("net/transport") {
TEST_CASE("a packet is pollable exactly one latency after it was sent, in both directions")
{
    Pair pair(conditions(kOneWayUs), conditions(kOneWayUs));
    REQUIRE(pair.client->send(0, Channel::Inputs, numbered(7)));
    REQUIRE(pair.server->send(1, Channel::Snapshots, numbered(8)));

    pair.clock.advanceUs(kOneWayUs - 1);
    CHECK_FALSE(anythingDue(*pair.server));
    CHECK_FALSE(anythingDue(*pair.client));

    pair.clock.advanceUs(1);
    // Connected was queued first, for the same instant, so it comes first.
    CHECK(nextEvent(*pair.server).type == TransportEventType::Connected);
    const TransportEvent atServer = nextEvent(*pair.server);
    CHECK(atServer.type == TransportEventType::Received);
    CHECK(atServer.packet.peer == 1);
    CHECK(atServer.packet.channel == Channel::Inputs);
    CHECK(indexOf(atServer.packet) == 7);
    CHECK_FALSE(anythingDue(*pair.server));

    CHECK(nextEvent(*pair.client).type == TransportEventType::Connected);
    const TransportEvent atClient = nextEvent(*pair.client);
    CHECK(atClient.type == TransportEventType::Received);
    CHECK(atClient.packet.peer == 0);
    CHECK(atClient.packet.channel == Channel::Snapshots);
    CHECK(indexOf(atClient.packet) == 8);
    CHECK_FALSE(anythingDue(*pair.client));
}

TEST_CASE("each direction has its own latency, and Connected waits for it")
{
    Pair pair(conditions(30'000, 10'000), conditions(50'000));
    // Sent before either end has seen Connected: jitter could land a packet at 20,000 µs, ahead of it, but a packet
    // never reaches an end before that end's Connected.
    for (uint32_t i = 0; i < 200; ++i) {
        REQUIRE(pair.client->send(0, Channel::Snapshots, numbered(i)));
    }

    pair.clock.advanceUs(29'999);
    CHECK_FALSE(anythingDue(*pair.server));
    pair.clock.advanceUs(1);
    const TransportEvent connected = nextEvent(*pair.server);
    CHECK(connected.type == TransportEventType::Connected);
    CHECK(connected.packet.peer == 1);

    pair.clock.advanceUs(19'999); // 49,999 µs
    CHECK_FALSE(anythingDue(*pair.client));
    pair.clock.advanceUs(1);
    const TransportEvent clientConnected = nextEvent(*pair.client);
    CHECK(clientConnected.type == TransportEventType::Connected);
    CHECK(clientConnected.packet.peer == 0);
}

TEST_CASE("an unreliable direction at 20 per mille delivers 98% of 100,000 packets")
{
    constexpr uint32_t kCount = 100'000;
    for (const Channel channel : kLossChannels) {
        Pair pair(conditions(kOneWayUs, 0, 20, 12345), conditions(0));
        for (uint32_t i = 0; i < kCount; ++i) {
            REQUIRE(pair.client->send(0, channel, numbered(i)));
        }
        pair.clock.advanceUs(kOneWayUs);
        const std::size_t received = drain(*pair.server).size();

        // 98,000 ± 200: 0.98 ± 0.002. The binomial's standard deviation is 44 packets.
        CHECK(received >= 97'800);
        CHECK(received <= 98'200);
        const LinkPairStats stats = pair.hub.stats(1);
        CHECK(stats.up.packetsSent == kCount);
        CHECK(stats.up.delivered == received);
        CHECK(stats.up.lost == kCount - received);
        CHECK(stats.up.lateDropped == 0);
        CHECK(stats.down.packetsSent == 0);
    }
}

TEST_CASE("the same seed loses the same packets, and the pattern depends on nothing else")
{
    constexpr uint32_t kCount = 2000;
    const auto lossy = [](uint32_t latencyUs, uint32_t jitterUs, uint64_t seed) {
        return conditions(latencyUs, jitterUs, 100, seed);
    };

    const std::vector<uint32_t> first = arrivals(lossy(kOneWayUs, 0, 5), Channel::Snapshots, kCount);
    const std::vector<uint32_t> again = arrivals(lossy(kOneWayUs, 0, 5), Channel::Snapshots, kCount);
    CHECK(first == again);
    CHECK(first.size() < kCount); // at 10%, some packets are lost: the comparison is not trivially equal

    const std::vector<uint32_t> otherSeed = arrivals(lossy(kOneWayUs, 0, 6), Channel::Snapshots, kCount);
    CHECK(sorted(otherSeed) != sorted(first));

    // Each packet takes the same two draws whatever the latency, the jitter and the channel say, so only the seed and
    // the packet's place in the stream decide its fate.
    const std::vector<uint32_t> jittery = arrivals(lossy(20'000, 15'000, 5), Channel::Snapshots, kCount);
    CHECK(sorted(jittery) == sorted(first));
    const std::vector<uint32_t> sequenced = arrivals(lossy(kOneWayUs, 0, 5), Channel::Inputs, kCount);
    CHECK(sorted(sequenced) == sorted(first));
}

TEST_CASE("the two directions of a link draw from different streams")
{
    constexpr uint32_t kCount = 1000;
    Pair pair(conditions(0, 0, 500, 9), conditions(0, 0, 500, 9));
    for (uint32_t i = 0; i < kCount; ++i) {
        REQUIRE(pair.client->send(0, Channel::Snapshots, numbered(i)));
        REQUIRE(pair.server->send(1, Channel::Snapshots, numbered(i)));
    }
    const std::vector<uint32_t> up = drain(*pair.server);
    const std::vector<uint32_t> down = drain(*pair.client);
    CHECK(up != down);
    // Both still lose about half: neither is a copy or the complement of the other.
    CHECK(up.size() > 400);
    CHECK(up.size() < 600);
    CHECK(down.size() > 400);
    CHECK(down.size() < 600);
}

TEST_CASE("the Reliable channel is never lost, even at 1000 per mille, while the unreliable ones lose everything")
{
    constexpr uint32_t kCount = 1000;
    Pair pair(conditions(kOneWayUs, 0, 1000), conditions(0));
    for (uint32_t i = 0; i < kCount; ++i) {
        REQUIRE(pair.client->send(0, Channel::Reliable, numbered(i)));
        REQUIRE(pair.client->send(0, Channel::Inputs, numbered(i)));
        REQUIRE(pair.client->send(0, Channel::Snapshots, numbered(i)));
    }
    pair.clock.advanceUs(kOneWayUs);

    std::vector<uint32_t> reliable;
    TransportEvent event;
    while (pair.server->poll(event)) {
        if (event.type == TransportEventType::Received) {
            CHECK(event.packet.channel == Channel::Reliable);
            reliable.push_back(indexOf(event.packet));
        }
    }
    std::vector<uint32_t> expected(kCount);
    std::iota(expected.begin(), expected.end(), 0u);
    CHECK(reliable == expected);

    const LinkStats up = pair.hub.stats(1).up;
    CHECK(up.packetsSent == 3 * kCount);
    CHECK(up.delivered == kCount);
    CHECK(up.lost == 2 * kCount);
}

TEST_CASE("jitter spreads arrivals evenly over latency ± jitter and never outside it")
{
    constexpr uint32_t kCount = 2000;
    Pair pair(conditions(kOneWayUs, kJitterUs, 0, 77), conditions(0));
    pair.settle(kOneWayUs);
    const int64_t sentAt = pair.clock.nowUs();
    for (uint32_t i = 0; i < kCount; ++i) {
        REQUIRE(pair.client->send(0, Channel::Snapshots, numbered(i)));
    }

    // Time runs in one-microsecond steps, so each packet's delay is measured exactly.
    pair.clock.advanceUs(kOneWayUs - kJitterUs - 1);
    CHECK(drain(*pair.server).empty()); // nothing is early: the earliest legal delay is 65,000
    std::vector<int64_t> delay(kCount, -1);
    for (uint32_t step = 0; step <= 2 * kJitterUs; ++step) {
        pair.clock.advanceUs(1);
        for (const uint32_t i : drain(*pair.server)) {
            REQUIRE(i < kCount);
            delay[i] = pair.clock.nowUs() - sentAt;
        }
    }

    // Every packet has arrived, inside [65,000, 85,000].
    const int64_t earliest = *std::ranges::min_element(delay);
    const int64_t latest = *std::ranges::max_element(delay);
    CHECK(earliest >= static_cast<int64_t>(kOneWayUs - kJitterUs));
    CHECK(latest <= static_cast<int64_t>(kOneWayUs + kJitterUs));
    // ... and spread over it: the extremes are near the ends and the mean is near the middle.
    CHECK(earliest < 66'000);
    CHECK(latest > 84'000);
    const int64_t mean = std::accumulate(delay.begin(), delay.end(), int64_t{0}) / kCount;
    CHECK(mean > 74'400);
    CHECK(mean < 75'600);
    CHECK(pair.hub.stats(1).up.delivered == kCount);
}

TEST_CASE("equal seeds give equal arrivals, in the same order")
{
    const LinkConditions up = conditions(kOneWayUs, kJitterUs, 20, 3);
    CHECK(arrivals(up, Channel::Snapshots, 500) == arrivals(up, Channel::Snapshots, 500));
    CHECK(arrivals(up, Channel::Snapshots, 500) !=
          arrivals(conditions(kOneWayUs, kJitterUs, 20, 4), Channel::Snapshots, 500));
}

TEST_CASE("Reliable packets arrive in send order whatever the jitter, each within latency ± jitter")
{
    constexpr uint32_t kCount = 500;
    constexpr int64_t kSpacingUs = 100; // far inside the jitter, so unordered arrivals would be certain
    Pair pair(conditions(kOneWayUs, kJitterUs, 0, 21), conditions(0));
    pair.settle(kOneWayUs);

    const int64_t start = pair.clock.nowUs();
    std::vector<int64_t> sentAt(kCount, -1);
    std::vector<int64_t> arrivedAt(kCount, -1);
    std::vector<uint32_t> order;
    uint32_t sent = 0;
    const int64_t end = start + kCount * kSpacingUs + kOneWayUs + kJitterUs;
    for (int64_t now = start; now <= end; ++now) {
        if (now > start) {
            pair.clock.advanceUs(1);
        }
        if (sent < kCount && (now - start) % kSpacingUs == 0) {
            sentAt[sent] = now;
            REQUIRE(pair.client->send(0, Channel::Reliable, numbered(sent)));
            ++sent;
        }
        for (const uint32_t i : drain(*pair.server)) {
            REQUIRE(i < kCount);
            arrivedAt[i] = now;
            order.push_back(i);
        }
    }

    std::vector<uint32_t> expected(kCount);
    std::iota(expected.begin(), expected.end(), 0u);
    CHECK(order == expected);
    for (uint32_t i = 0; i < kCount; ++i) {
        CHECK(arrivedAt[i] - sentAt[i] >= static_cast<int64_t>(kOneWayUs - kJitterUs));
        CHECK(arrivedAt[i] - sentAt[i] <= static_cast<int64_t>(kOneWayUs + kJitterUs));
    }
}

TEST_CASE("on Inputs, a packet overtaken by a newer one is dropped and counted")
{
    constexpr uint32_t kCount = 400;
    constexpr int64_t kSpacingUs = 500; // inside the jitter: many packets are overtaken
    const LinkConditions up = conditions(kOneWayUs, kJitterUs, 0, 11);

    // The same seed on the unsequenced channel shows which packet arrives when, since each packet's delay depends only
    // on the seed and its place in the stream. A packet is overtaken exactly when a newer one arrives before it.
    const auto sendSpaced = [&](Channel channel) {
        Pair pair(up, conditions(0));
        for (uint32_t i = 0; i < kCount; ++i) {
            REQUIRE(pair.client->send(0, channel, numbered(i)));
            pair.clock.advanceUs(kSpacingUs);
        }
        pair.clock.advanceUs(1'000'000);
        std::vector<uint32_t> got = drain(*pair.server);
        return std::pair{got, pair.hub.stats(1).up};
    };
    const auto [unsequenced, unsequencedStats] = sendSpaced(Channel::Snapshots);
    const auto [sequenced, sequencedStats] = sendSpaced(Channel::Inputs);

    CHECK(unsequenced.size() == kCount);
    CHECK(unsequencedStats.lateDropped == 0);
    CHECK_FALSE(std::ranges::is_sorted(unsequenced)); // the premise: the jitter really does reorder these

    std::vector<uint32_t> expected;
    uint32_t newest = 0;
    bool any = false;
    for (const uint32_t i : unsequenced) {
        if (!any || i > newest) {
            expected.push_back(i);
            newest = i;
            any = true;
        }
    }
    CHECK(sequenced == expected);
    CHECK(std::ranges::is_sorted(sequenced));
    CHECK(sequenced.size() < kCount);
    CHECK(sequencedStats.lateDropped == kCount - expected.size());
    CHECK(sequencedStats.delivered == expected.size());
    CHECK(sequencedStats.delivered + sequencedStats.lateDropped + sequencedStats.lost == sequencedStats.packetsSent);
}

TEST_CASE("on Snapshots, two packets sent at one instant both arrive, even when the jitter swaps them")
{
    int swapped = 0;
    int inOrder = 0;
    for (uint64_t seed = 1; seed <= 100; ++seed) {
        const LinkConditions up = conditions(kOneWayUs, kJitterUs, 0, seed);
        const std::vector<uint32_t> unsequenced = arrivals(up, Channel::Snapshots, 2);
        REQUIRE(unsequenced.size() == 2); // never dropped, whatever the order
        REQUIRE(sorted(unsequenced) == std::vector<uint32_t>{0, 1});

        // The same two packets on Inputs: the swapped pair loses its older packet; the other pair is untouched.
        const std::vector<uint32_t> sequenced = arrivals(up, Channel::Inputs, 2);
        if (unsequenced.front() == 1) {
            ++swapped;
            CHECK(sequenced == std::vector<uint32_t>{1});
        } else {
            ++inOrder;
            CHECK(sequenced == std::vector<uint32_t>{0, 1});
        }
    }
    CHECK(swapped > 0);
    CHECK(inOrder > 0);
}

TEST_CASE("jitter larger than the latency never carries a packet back before it was sent")
{
    // The delay is clamped at zero, so a packet lands between its send time and 11,000 µs after it. Packets sent 11,000
    // µs apart therefore cannot overtake each other; an unclamped negative delay would let a later one land first.
    constexpr uint32_t kCount = 200;
    constexpr int64_t kSpacingUs = 11'000;
    for (const Channel channel : {Channel::Snapshots, Channel::Inputs}) {
        Pair pair(conditions(1000, kJitterUs, 0, 31), conditions(0));
        for (uint32_t i = 0; i < kCount; ++i) {
            REQUIRE(pair.client->send(0, channel, numbered(i)));
            pair.clock.advanceUs(kSpacingUs);
        }
        pair.clock.advanceUs(kSpacingUs);
        std::vector<uint32_t> expected(kCount);
        std::iota(expected.begin(), expected.end(), 0u);
        CHECK(drain(*pair.server) == expected);
        CHECK(pair.hub.stats(1).up.lateDropped == 0);
    }
}

TEST_CASE("a payload over kMaxPacketPayload is refused and counted, and exactly kMaxPacketPayload is sent")
{
    Pair pair(conditions(1000), conditions(1000));
    const std::vector<uint8_t> tooBig = numbered(1, kMaxPacketPayload + 1);
    const std::vector<uint8_t> largest = numbered(2, kMaxPacketPayload);

    CHECK_FALSE(pair.client->send(0, Channel::Inputs, tooBig));
    LinkPairStats stats = pair.hub.stats(1);
    CHECK(stats.up.oversizeRejected == 1);
    CHECK(stats.up.packetsSent == 0);
    CHECK(stats.up.payloadBytes == 0);
    CHECK(stats.down.oversizeRejected == 0);

    CHECK(pair.client->send(0, Channel::Inputs, largest));
    stats = pair.hub.stats(1);
    CHECK(stats.up.oversizeRejected == 1);
    CHECK(stats.up.packetsSent == 1);
    CHECK(stats.up.payloadBytes == kMaxPacketPayload);

    // The server's side counts in the other direction, on every channel.
    CHECK_FALSE(pair.server->send(1, Channel::Reliable, tooBig));
    CHECK_FALSE(pair.server->send(1, Channel::Snapshots, tooBig));
    stats = pair.hub.stats(1);
    CHECK(stats.down.oversizeRejected == 2);
    CHECK(stats.down.packetsSent == 0);

    // Nothing of the refused packets goes out, and the largest one arrives whole.
    pair.clock.advanceUs(1000);
    CHECK(nextEvent(*pair.server).type == TransportEventType::Connected);
    const TransportEvent arrived = nextEvent(*pair.server);
    CHECK(arrived.packet.size == kMaxPacketPayload);
    CHECK_FALSE(anythingDue(*pair.server));
}

TEST_CASE("the link counts payload bytes and the nominal wire cost of every packet")
{
    Pair pair(conditions(0), conditions(0));
    for (uint32_t i = 0; i < 100; ++i) {
        REQUIRE(pair.client->send(0, Channel::Inputs, numbered(i, 100)));
    }
    LinkPairStats stats = pair.hub.stats(1);
    CHECK(stats.up.packetsSent == 100);
    CHECK(stats.up.payloadBytes == 10'000);
    CHECK(stats.up.wireBytes() == 14'000); // 10,000 + 100 × 40
    CHECK(stats.down.packetsSent == 0);
    CHECK(stats.down.wireBytes() == 0);

    // The server's packets count in the other direction, over every channel.
    REQUIRE(pair.server->send(1, Channel::Reliable, numbered(0, 10)));
    REQUIRE(pair.server->send(1, Channel::Snapshots, numbered(1, 20)));
    stats = pair.hub.stats(1);
    CHECK(stats.up.wireBytes() == 14'000);
    CHECK(stats.down.packetsSent == 2);
    CHECK(stats.down.payloadBytes == 30);
    CHECK(stats.down.wireBytes() == 110);

    static_assert(kAssumedWireOverheadBytes == 40);
}

TEST_CASE("lost packets still cost wire bytes, and a peer nobody connected has no stats")
{
    Pair pair(conditions(0, 0, 1000), conditions(0));
    for (uint32_t i = 0; i < 50; ++i) {
        REQUIRE(pair.client->send(0, Channel::Snapshots, numbered(i, 60))); // the sender cannot tell: true
    }
    const LinkStats up = pair.hub.stats(1).up;
    CHECK(up.packetsSent == 50);
    CHECK(up.lost == 50);
    CHECK(up.delivered == 0);
    CHECK(up.payloadBytes == 3000);
    CHECK(up.wireBytes() == 5000);

    for (const PeerId peer : {PeerId{0}, PeerId{2}, PeerId{99}}) {
        CHECK(pair.hub.stats(peer).up.packetsSent == 0);
        CHECK(pair.hub.stats(peer).down.packetsSent == 0);
    }
}

TEST_CASE("a server with several clients hands over what is due in arrival order, and each link counts alone")
{
    ManualClock clock;
    LoopbackHub hub(clock);
    const std::unique_ptr<Transport> server = hub.listen();
    const std::unique_ptr<Transport> slow = hub.connect(conditions(10'000), conditions(10'000));
    const std::unique_ptr<Transport> fast = hub.connect(conditions(5'000), conditions(5'000));
    REQUIRE(slow->send(0, Channel::Reliable, numbered(100)));
    REQUIRE(fast->send(0, Channel::Reliable, numbered(200)));
    REQUIRE(fast->send(0, Channel::Reliable, numbered(201)));

    clock.advanceUs(10'000);
    // Client 2 is nearer, so its Connected and packets come first although it connected and sent second.
    const std::array<std::pair<TransportEventType, PeerId>, 5> order = {
        std::pair{TransportEventType::Connected, PeerId{2}}, std::pair{TransportEventType::Received, PeerId{2}},
        std::pair{TransportEventType::Received, PeerId{2}},  std::pair{TransportEventType::Connected, PeerId{1}},
        std::pair{TransportEventType::Received, PeerId{1}},
    };
    for (const auto& [type, peer] : order) {
        const TransportEvent event = nextEvent(*server);
        CHECK(event.type == type);
        CHECK(event.packet.peer == peer);
    }
    CHECK_FALSE(anythingDue(*server));

    CHECK(hub.stats(1).up.packetsSent == 1);
    CHECK(hub.stats(1).up.delivered == 1);
    CHECK(hub.stats(2).up.packetsSent == 2);
    CHECK(hub.stats(2).up.delivered == 2);
}

TEST_CASE("a client that connects before the server listens is heard once it does")
{
    ManualClock clock;
    LoopbackHub hub(clock);
    const std::unique_ptr<Transport> client = hub.connect(conditions(2000), conditions(2000));
    REQUIRE(client->send(0, Channel::Reliable, numbered(5)));
    clock.advanceUs(1000);
    const std::unique_ptr<Transport> server = hub.listen();
    REQUIRE(server.get() != nullptr);
    CHECK_FALSE(anythingDue(*server));

    clock.advanceUs(1000);
    CHECK(nextEvent(*server).type == TransportEventType::Connected);
    const TransportEvent received = nextEvent(*server);
    CHECK(received.type == TransportEventType::Received);
    CHECK(received.packet.peer == 1);
}

TEST_CASE("a disconnect arrives one latency later, after earlier Reliable packets, and drops what was coming back")
{
    Pair pair(conditions(30'000), conditions(50'000));
    pair.settle(50'000);
    REQUIRE(pair.client->send(0, Channel::Reliable, numbered(1))); // due at 80,000
    REQUIRE(pair.server->send(1, Channel::Reliable, numbered(2))); // due at 100,000, but its receiver leaves first
    REQUIRE(pair.server->send(1, Channel::Snapshots, numbered(3)));
    pair.clock.advanceUs(1000);
    pair.client->disconnect(0); // due at 81,000

    pair.clock.advanceUs(28'999); // 79,999
    CHECK_FALSE(anythingDue(*pair.server));
    pair.clock.advanceUs(1);
    CHECK(nextEvent(*pair.server).type == TransportEventType::Received);
    pair.clock.advanceUs(999); // 80,999
    CHECK_FALSE(anythingDue(*pair.server));
    pair.clock.advanceUs(1);
    const TransportEvent gone = nextEvent(*pair.server);
    CHECK(gone.type == TransportEventType::Disconnected);
    CHECK(gone.packet.peer == 1);
    CHECK_FALSE(anythingDue(*pair.server));

    // The end that closed it hears nothing more, and can send nothing.
    CHECK_FALSE(pair.client->send(0, Channel::Reliable, numbered(4)));
    CHECK_FALSE(pair.server->send(1, Channel::Reliable, numbered(5)));
    pair.clock.advanceUs(1'000'000);
    CHECK_FALSE(anythingDue(*pair.client));
    const LinkStats down = pair.hub.stats(1).down; // what was still on its way to the departed end is lost
    CHECK(down.packetsSent == 2);
    CHECK(down.delivered == 0);
    CHECK(down.lost == 2);
}

TEST_CASE("a disconnect by the server, or by a destroyed endpoint, reaches the other end after its latency")
{
    Pair pair(conditions(30'000), conditions(50'000));
    pair.settle(50'000);
    pair.server->disconnect(1);
    CHECK_FALSE(pair.server->send(1, Channel::Reliable, numbered(1)));
    pair.clock.advanceUs(49'999);
    CHECK_FALSE(anythingDue(*pair.client));
    pair.clock.advanceUs(1);
    const TransportEvent fromServer = nextEvent(*pair.client);
    CHECK(fromServer.type == TransportEventType::Disconnected);
    CHECK(fromServer.packet.peer == 0);

    Pair second(conditions(30'000), conditions(50'000));
    second.settle(50'000);
    second.client.reset(); // destroying an endpoint disconnects it
    CHECK_FALSE(second.server->send(1, Channel::Reliable, numbered(1)));
    second.clock.advanceUs(29'999);
    CHECK_FALSE(anythingDue(*second.server));
    second.clock.advanceUs(1);
    const TransportEvent fromClient = nextEvent(*second.server);
    CHECK(fromClient.type == TransportEventType::Disconnected);
    CHECK(fromClient.packet.peer == 1);
}

TEST_CASE("a packet that would land after the Disconnected is discarded, not delivered late")
{
    // The client sends one packet and disconnects at once. Its Disconnected is due at exactly 75,000 µs; the packet,
    // with ± 10 ms of jitter, lands before or after that, and may never come after it.
    int before = 0;
    int after = 0;
    for (uint64_t seed = 1; seed <= 64; ++seed) {
        Pair pair(conditions(kOneWayUs, kJitterUs, 0, seed), conditions(0));
        REQUIRE(pair.client->send(0, Channel::Snapshots, numbered(1)));
        pair.client->disconnect(0);
        pair.clock.advanceUs(1'000'000);

        bool receivedPacket = false;
        bool disconnected = false;
        TransportEvent event;
        while (pair.server->poll(event)) {
            if (event.type == TransportEventType::Received) {
                CHECK_FALSE(disconnected); // nothing arrives after the link is gone
                receivedPacket = true;
            } else if (event.type == TransportEventType::Disconnected) {
                disconnected = true;
            }
        }
        CHECK(disconnected);
        const LinkStats up = pair.hub.stats(1).up;
        CHECK(up.packetsSent == 1);
        CHECK(up.delivered == (receivedPacket ? 1u : 0u));
        CHECK(up.lost == (receivedPacket ? 0u : 1u));
        ++(receivedPacket ? before : after);
    }
    CHECK(before > 0);
    CHECK(after > 0);
}

TEST_CASE("a sender thread and a polling thread move 100,000 packets over a lossless link")
{
    constexpr uint32_t kCount = kThreadPackets;
    Pair pair(conditions(500), conditions(500));
    pair.settle(500);

    std::atomic<uint32_t> refused{0};
    std::thread sender([&] {
        for (uint32_t i = 0; i < kCount; ++i) {
            if (!pair.client->send(0, Channel::Inputs, numbered(i))) {
                ++refused;
            }
            if (i % 4096 == 0) {
                (void)pair.hub.stats(1); // reading the counters mid-flight is safe too
            }
        }
    });

    // This thread moves virtual time on and answers every packet it receives; it gives up after a minute of wall time,
    // so a lost or stuck packet fails the case rather than hanging it.
    uint32_t received = 0;
    uint32_t outOfOrder = 0;
    uint32_t refusedReplies = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    TransportEvent event;
    while (received < kCount && std::chrono::steady_clock::now() < deadline) {
        if (pair.server->poll(event)) {
            if (event.type == TransportEventType::Received) {
                outOfOrder += indexOf(event.packet) != received ? 1u : 0u;
                ++received;
                refusedReplies += pair.server->send(1, Channel::Snapshots, numbered(received)) ? 0u : 1u;
            }
        } else {
            pair.clock.advanceUs(50);
            std::this_thread::yield();
        }
    }
    sender.join();

    CHECK(refused == 0);
    CHECK(received == kCount);
    CHECK(outOfOrder == 0);
    CHECK(refusedReplies == 0);

    pair.clock.advanceUs(1000);
    CHECK(drain(*pair.client).size() == kCount);
    const LinkPairStats stats = pair.hub.stats(1);
    CHECK(stats.up.packetsSent == kCount);
    CHECK(stats.up.delivered == kCount);
    CHECK(stats.up.lost == 0);
    CHECK(stats.up.lateDropped == 0);
    CHECK(stats.up.payloadBytes == 4ull * kCount);
    CHECK(stats.down.packetsSent == kCount);
    CHECK(stats.down.delivered == kCount);
    CHECK(stats.down.lost == 0);
}
} // TEST_SUITE("net/transport")
