// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/server/MatchServerThread.hpp"

#include "core/FpEnv.hpp"
#include "core/Log.hpp"

#include <chrono>
#include <memory>
#include <utility>

namespace kr::net {

namespace {

// How long the thread sleeps between pumps. A tick is 16.7 ms, so 1 ms keeps the start of each tick within about a
// millisecond of its due time, and a stalled thread catches up at 8 ticks per pump.
constexpr std::chrono::milliseconds kPumpInterval{1};

} // namespace

MatchServerThread::MatchServerThread(MatchConfig cfg, Transport& transport, const Clock& clock)
    : cfg_(std::move(cfg)), transport_(transport), clock_(clock)
{
}

MatchServerThread::~MatchServerThread()
{
    stop();
}

void MatchServerThread::setSeatBrain(uint8_t seat, SeatBrain brain)
{
    if (started_) {
        KR_LOG_ERROR("match server thread: a brain for seat %u after start() is refused", static_cast<unsigned>(seat));
        return;
    }
    brains_.emplace_back(seat, std::move(brain));
}

void MatchServerThread::setTickObserver(TickObserver observer)
{
    if (started_) {
        KR_LOG_ERROR("match server thread: a tick observer after start() is refused");
        return;
    }
    observer_ = std::move(observer);
}

void MatchServerThread::start()
{
    // Once only, even after stop(): the brains and the observer went to the first server, so a second one would be a
    // match nobody drives, with its tick() starting over.
    if (started_) {
        return;
    }
    started_ = true;
    stopRequested_.store(false, std::memory_order_relaxed);
    thread_ = std::thread([this] { run(); });
}

void MatchServerThread::stop()
{
    if (!thread_.joinable()) {
        return;
    }
    stopRequested_.store(true, std::memory_order_release);
    thread_.join();
}

sim::Tick MatchServerThread::tick() const
{
    return tick_.load(std::memory_order_relaxed);
}

std::vector<ClientLinkStats> MatchServerThread::linkStats() const
{
    return finalStats_;
}

uint32_t MatchServerThread::eventsDroppedInStep() const
{
    return finalEventsDropped_;
}

uint64_t MatchServerThread::ownerThreadViolations() const
{
    return finalViolations_;
}

void MatchServerThread::run()
{
    // A new thread does not reliably start in the simulation's floating-point state: Linux threads inherit their
    // creator's MXCSR and Windows threads start at 0x1F80 (ADR-002 rule 4). This one opens its own for its lifetime.
    const core::ScopedSimFpState fpState;
    // On the heap: the server is large, and a thread's stack may be small (Windows' default is 1 MB).
    auto server = std::make_unique<MatchServer>(cfg_, transport_, clock_);
    for (auto& [seat, brain] : brains_) {
        server->setSeatBrain(seat, std::move(brain));
    }
    brains_.clear();
    if (observer_) {
        server->setTickObserver(std::move(observer_));
    }
    while (!stopRequested_.load(std::memory_order_acquire)) {
        server->pump();
        tick_.store(server->tick(), std::memory_order_relaxed);
        std::this_thread::sleep_for(kPumpInterval);
    }
    // Read before the server goes: after stop() the owner reads these, and the server is destroyed here, on its own
    // thread, as its physics world belongs to it.
    finalStats_ = server->linkStats();
    finalEventsDropped_ = server->eventsDroppedInStep();
    finalViolations_ = server->ownerThreadViolations();
}

} // namespace kr::net
