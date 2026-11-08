// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Jolt's process-wide set-up: its allocator, its type factory and collision dispatch tables, and its trace output,
// done once on first use. A PhysicsWorld is built on whichever thread asks (the client's simulation thread, the
// server's, a test's), and several can start together, so the set-up runs through std::call_once rather than a static
// initialiser, which would run before main() (ADR-005's initialisation-order rule).
#include "core/Log.hpp"

#include <Jolt/Jolt.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/IssueReporting.h>
#include <Jolt/Core/Memory.h>
#include <Jolt/RegisterTypes.h>
#include <array>
#include <cstdarg>
#include <cstdio>
#include <mutex>

namespace kr::sim {

namespace {

// Jolt's own diagnostics (a failed assert in a Debug build says what and where) go to our log, not to stderr.
void traceToLog(const char* format, ...)
{
    std::array<char, 512> text{};
    va_list args;
    va_start(args, format);
    std::vsnprintf(text.data(), text.size(), format, args);
    va_end(args);
    KR_LOG_WARN("jolt: %s", text.data());
}

} // namespace

// Declared in PhysicsWorld.cpp, the only caller.
void ensureJoltRuntime()
{
    static std::once_flag once;
    std::call_once(once, [] {
        JPH::RegisterDefaultAllocator();
        JPH::Trace = traceToLog;
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();
    });
}

} // namespace kr::sim
