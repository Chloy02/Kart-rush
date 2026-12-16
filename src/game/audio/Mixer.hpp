// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// ADR-001's own mixer (M6 D18): 8 engine voices, 24 one-shot voices (the oldest is stolen), one music voice with a
// 0.5 s crossfade, the buses master x (effects or music), and a soft limiter. Plain code with no raylib (rule P6):
// Sfx.cpp feeds one raylib AudioStream from render() in the device's callback, and tests drive it single-threaded.
//
// Threads (rule P3 as amended by D18): the main thread only posts commands (play, setEngine, setMusic, setBus) to a
// single-producer, single-consumer queue of kCommandCapacity; the audio thread only calls render(), which drains the
// queue and then mixes. render() neither allocates nor locks. The state lives behind State (Mixer.cpp), so the mixer's
// insides change without touching this header.
#pragma once

#include "game/audio/Music.hpp"
#include "game/audio/Synth.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace kr::game {

inline constexpr int kEngineVoices = 8, kOneShotVoices = 24, kMixRate = 44100, kCommandCapacity = 256;

// The buses' gains, 0 to 1: an effect sounds at master x effects, the music at master x music.
struct MixBus {
    float master = 0.8f, effects = 1.0f, music = 0.7f;
};

// One seat's engine: the loop resampled at `rate` (1: as synthesised), at `gain` (0: silent), at `pan` (0 left, 0.5
// centre, 1 right). Changes are ramped over one buffer.
struct EngineVoice {
    float rate = 1.0f, gain = 0.0f, pan = 0.5f;
};

class Mixer {
  public:
    Mixer();
    ~Mixer();
    Mixer(const Mixer&) = delete;
    Mixer& operator=(const Mixer&) = delete;

    // Before the device starts; immutable afterwards (the audio thread reads them). `sfx` is indexed by SfxId, mono at
    // kMixRate; `engineLoop` is mono and loops; `music` is indexed by MusicTrack.
    void load(std::vector<std::vector<int16_t>> sfx, std::vector<int16_t> engineLoop, std::vector<MusicBuffer> music);

    // Main thread: each posts one command; a full queue drops it and counts it. A dropped setMusic or setBus is also
    // kept, the latest of each, for retryPending() (review M2: an engine flood must not lose the music for good).
    void play(SfxId id, float pan, float gain);
    void setEngine(uint8_t seat, EngineVoice v);
    void setMusic(std::optional<MusicTrack> t); // nullopt: no music; a change crossfades over 0.5 s
    void setBus(MixBus b);
    // Main thread, once a frame (SfxBank::update): posts the kept setMusic and setBus; one dropped again is counted and
    // kept again.
    void retryPending();

    // The audio thread (or a test): drains the commands, then mixes `frames` stereo frames into `interleaved` (L, R,
    // L, R...), each sample limited to [-1, 1].
    void render(float* interleaved, int frames);
    // The commands dropped because the queue was full, since construction.
    [[nodiscard]] uint32_t droppedCommands() const;

  private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace kr::game
