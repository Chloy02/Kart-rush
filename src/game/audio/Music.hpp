// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The music (M6 D19): original tracks from a small sequencer in code, each pre-rendered at start-up into a loop.
// Pure functions, so tests listen to the samples and never touch an audio device (rule P9). raylib's names are Music,
// Sound and Wave, so these are MusicTrack and MusicBuffer.
#pragma once

#include <cstdint>
#include <vector>

// Opaque here, as in PracticeSetup.hpp; sim/world/Arenas.hpp gives the values.
namespace kr::sim {
enum class ArenaId : uint8_t;
} // namespace kr::sim

namespace kr::game {

// Menu plays on the title, the setup and the results; Arena1 on Proving Grounds, Arena2 on Sky Docks, Arena3 on Lava
// Isle (v1.1 P0-2: before, it shared Arena1); FinalMinute in every match's last 60 s (v1.1 P0-3).
enum class MusicTrack : uint8_t { Menu, Arena1, Arena2, Arena3, FinalMinute, Count };

// The arena's own track: Arena2 on Sky Docks, Arena3 on Lava Isle, Arena1 on any other (Proving Grounds' since M6, and
// Lock Yard's since v1.2).
[[nodiscard]] MusicTrack arenaTrack(sim::ArenaId arena);

struct MusicBuffer {
    std::vector<int16_t> stereo; // interleaved L/R; loops end to start
    int bpm = 0, bars = 0;       // the loop's tempo and its length in bars of 4/4: bars x 4 x 60 / bpm seconds
};

// The track's whole loop at `sampleRate`. The same track and rate always give the same samples.
[[nodiscard]] MusicBuffer composeTrack(MusicTrack t, int sampleRate);

} // namespace kr::game
