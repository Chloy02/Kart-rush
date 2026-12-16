// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Playing the synthesised effects (M3 D18), the engines and the music (M6 D18) through ADR-001's own Mixer: one raylib
// AudioStream whose callback runs Mixer::render on the device's thread. raylib stays in Sfx.cpp (rule P6).
#pragma once

#include "core/Vec3.hpp"
#include "game/app/ChaseCamera.hpp"
#include "game/audio/Mixer.hpp"
#include "game/audio/Music.hpp"
#include "game/audio/Synth.hpp"

#include <cstdint>
#include <memory>
#include <optional>

namespace kr::game {

// pan: 0 left, 0.5 centre, 1 right. volume: 0 to 1.
struct SfxMix {
    float pan = 0.5f, volume = 0.0f;
};

// Where `source` sits for the camera: pan from its side of the view, volume 1 / (1 + d / 10) at d metres, 0 beyond
// 80 m. A source on the camera, or a camera with no direction, is centred; a non-finite source is silent.
[[nodiscard]] SfxMix mixFor(const CameraView& listener, core::Vec3 source);

class SfxBank {
  public:
    SfxBank();
    ~SfxBank(); // shutdown()
    SfxBank(const SfxBank&) = delete;
    SfxBank& operator=(const SfxBank&) = delete;

    // Opens the audio device, synthesises the effects, the engine loop and the music into the Mixer, and starts its
    // stream. Only when rule P9 allows it (platform::audioRefusal). false, logged once, when there is no device or no
    // stream: the game then runs silent, which is not an error.
    [[nodiscard]] bool init();
    // Stops the stream and closes the device; before CloseWindow. Safe to call twice.
    void shutdown();
    // Starts the effect on one of the Mixer's 24 one-shot voices (the oldest is stolen when all sound). StingerRound
    // and SentryRound each start at most one voice every 3 ticks (50 ms), whoever fires. Nothing happens before init()
    // or at volume 0.
    void play(SfxId id, float pan, float volume);
    void play(SfxId id, SfxMix mix) { play(id, mix.pan, mix.volume); }
    // M6 D18, over the Mixer: `seat`'s engine voice (0 to 7), the music (nullopt: none; a change crossfades over 0.5 s)
    // and the buses. Nothing happens before init() or when the game runs silent.
    void setEngine(uint8_t seat, EngineVoice v);
    void setMusic(std::optional<MusicTrack> t);
    void setBus(MixBus b);
    // Once a frame (App): a setMusic or setBus that the Mixer's full queue dropped, posted again (Mixer::retryPending).
    void update();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace kr::game
