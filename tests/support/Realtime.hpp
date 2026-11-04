// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Real-time test cases run on the wall clock: a server thread that ticks at 60 Hz, clients that wait for packets.
// They live only in files named *RealtimeTest.cpp and are judged only through ctest, which sets KR_REALTIME=1 on those
// files' tests alone (CMakeLists.txt), at integration points where nothing else loads the machine. Every other run,
// a direct kr_tests in the Linux container or under Wine, and `ctest -E Realtime`, leaves them out (M4).
//
// A real-time case starts with KR_REALTIME_ONLY();, which returns from it, with a MESSAGE saying so, unless
// KR_REALTIME is 1. A test includes this header as "support/Realtime.hpp".
#pragma once

#include <cstdlib>
#include <doctest/doctest.h>
#include <string_view>

namespace kr::test {

// Whether this run is one that judges real-time cases: KR_REALTIME is exactly "1".
[[nodiscard]] inline bool realtimeEnabled()
{
    const char* value = std::getenv("KR_REALTIME");
    return value != nullptr && std::string_view(value) == "1";
}

} // namespace kr::test

#define KR_REALTIME_ONLY()                                                                                             \
    do {                                                                                                               \
        if (!::kr::test::realtimeEnabled()) {                                                                          \
            MESSAGE("skipped: a real-time case runs only through ctest, which sets KR_REALTIME=1");                    \
            return;                                                                                                    \
        }                                                                                                              \
    } while (false)
