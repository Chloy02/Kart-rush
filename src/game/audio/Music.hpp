// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The music (M6 D19): three original tracks from a small sequencer in code, each pre-rendered at start-up into a loop.
// Pure functions, so tests listen to the samples and never touch an audio device (rule P9). raylib's names are Music,
// Sound and Wave, so these are MusicTrack and MusicBuffer.
#pragma once

#include <cstdint>
#include <vector>

namespace kr::game {

// Menu plays on the title, the setup and the results; Arena1 on Proving Grounds and Lava Isle; Arena2 on Sky Docks.
enum class MusicTrack : uint8_t { Menu, Arena1, Arena2, Count };

struct MusicBuffer {
    std::vector<int16_t> stereo; // interleaved L/R; loops end to start
    int bpm = 0, bars = 0;       // the loop's tempo and its length in bars of 4/4: bars x 4 x 60 / bpm seconds
};

// The track's whole loop at `sampleRate`. The same track and rate always give the same samples.
[[nodiscard]] MusicBuffer composeTrack(MusicTrack t, int sampleRate);

} // namespace kr::game
