// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The first sound effects (M3 D18): synthesised at start-up, in HillRush's way, from nothing but code. Pure functions,
// so tests listen to them as sample buffers and never touch an audio device (rule P9).
#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace kr::game {

enum class SfxId : uint8_t {
    RocketLaunch,
    Explosion,
    MineDrop,
    MineBlast,
    StingerRound,
    Pickup,
    SpikeOn,
    Hit,
    Wreck,
    Respawn,
    MatchEnd,
};
inline constexpr int kSfxCount = 11;

// Each effect's length, indexed by SfxId: synth gives sampleRate x ms / 1000 samples.
inline constexpr std::array<uint16_t, kSfxCount> kSfxMilliseconds{450, 900, 180,  1100, 60,  350,
                                                                  500, 120, 1200, 600,  1400};

// The rate SfxBank synthesises at; raylib converts to the device's.
inline constexpr int kSfxSampleRate = 44100;

// The effect's mono samples, peaking at most at 90% of full scale. The same id and rate always give the same samples.
[[nodiscard]] std::vector<int16_t> synth(SfxId id, int sampleRate);

} // namespace kr::game
