// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Playing the synthesised effects (M3 D18) through raylib's sounds, panned and attenuated by distance from the camera.
// ADR-001's own mixer replaces this with M6's engine voices and music. raylib stays in Sfx.cpp (rule P6).
#pragma once

#include "core/Vec3.hpp"
#include "game/app/ChaseCamera.hpp"
#include "game/audio/Synth.hpp"

#include <memory>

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

    // Opens the audio device and loads every effect with 4 voices each. Only when rule P9 allows it
    // (platform::audioRefusal). false, logged once, when there is no device: the game then runs silent, which is not
    // an error.
    [[nodiscard]] bool init();
    // Unloads the effects and closes the device; before CloseWindow. Safe to call twice.
    void shutdown();
    // Starts one of the effect's voices (the oldest is cut short when all 4 sound). StingerRound starts at most one
    // voice every 3 ticks (50 ms), whoever fires. Nothing happens before init() or at volume 0.
    void play(SfxId id, float pan, float volume);
    void play(SfxId id, SfxMix mix) { play(id, mix.pan, mix.volume); }

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace kr::game
