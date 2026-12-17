// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The music's start-up budget (M6 D19): every track (three in M6, five since v1.1) synthesises in at most 300 ms
// together. A wall-clock budget,
// so it is a real-time case (tests/support/Realtime.hpp): judged only through ctest, at integration points where
// nothing else loads the machine, and never under the sanitizers' Debug build.
#include "game/audio/Music.hpp"
#include "support/Realtime.hpp"

#include <chrono>
#include <cstddef>
#include <doctest/doctest.h>

TEST_SUITE("realtime/music") {
TEST_CASE("real time: every track synthesises in at most 300 ms together")
{
    KR_REALTIME_ONLY();
    const auto start = std::chrono::steady_clock::now();
    size_t frames = 0;
    for (int t = 0; t < static_cast<int>(kr::game::MusicTrack::Count); ++t) {
        frames += kr::game::composeTrack(static_cast<kr::game::MusicTrack>(t), 44100).stereo.size() / 2;
    }
    const auto spent = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    MESSAGE("composed " << frames << " frames (" << static_cast<double>(frames) / 44100.0 << " s of music) in " << spent
                        << " ms");
#ifndef KR_SANITIZE
    CHECK(spent <= 300.0);
#endif
}
} // TEST_SUITE("realtime/music")
