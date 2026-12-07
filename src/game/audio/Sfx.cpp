// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/audio/Sfx.hpp"

#include "core/Log.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <raylib.h>
#include <vector>

namespace kr::game {

namespace {

constexpr int kVoices = 4;
constexpr float kSilentBeyondM = 80.0f;
constexpr auto kStingerVoiceGap = std::chrono::milliseconds(50); // 3 ticks at 60 Hz

} // namespace

struct SfxBank::Impl {
    struct Effect {
        ::Sound sound{};                       // owns the samples; never played itself
        std::array<::Sound, kVoices> voices{}; // aliases: each has its own pan, volume and play position
        int next = 0;
    };
    std::array<Effect, kSfxCount> effects{};
    std::chrono::steady_clock::time_point nextStinger{};
    bool ready = false;
};

SfxMix mixFor(const CameraView& listener, core::Vec3 source)
{
    const core::Vec3 toSource = source - listener.eye;
    const core::Vec3 right = core::normalized(core::cross(listener.target - listener.eye, listener.up));
    const float d = core::length(toSource);
    SfxMix mix;
    mix.pan = 0.5f + 0.5f * core::dot(core::normalized(toSource), right); // normalized gives 0, never NaN
    mix.volume = d <= kSilentBeyondM ? 1.0f / (1.0f + d / 10.0f) : 0.0f;  // a NaN distance fails the test: silent
    return mix;
}

SfxBank::SfxBank() : impl_(std::make_unique<Impl>()) {}

SfxBank::~SfxBank()
{
    shutdown();
}

bool SfxBank::init()
{
    if (impl_->ready) {
        return true;
    }
    InitAudioDevice();
    if (!IsAudioDeviceReady()) {
        KR_LOG_WARN("no audio device: the game runs silent");
        return false;
    }
    for (int i = 0; i < kSfxCount; ++i) {
        std::vector<int16_t> pcm = synth(static_cast<SfxId>(i), kSfxSampleRate);
        Wave wave{};
        wave.frameCount = static_cast<unsigned>(pcm.size());
        wave.sampleRate = kSfxSampleRate;
        wave.sampleSize = 16;
        wave.channels = 1;
        wave.data = pcm.data();
        Impl::Effect& effect = impl_->effects[static_cast<size_t>(i)];
        effect.sound = LoadSoundFromWave(wave); // copies the samples, converted to the device's format
        for (::Sound& voice : effect.voices) {
            voice = LoadSoundAlias(effect.sound);
        }
    }
    impl_->ready = true;
    KR_LOG_INFO("sound: %d effects, %d voices each", kSfxCount, kVoices);
    return true;
}

void SfxBank::shutdown()
{
    if (!impl_->ready) {
        return;
    }
    for (Impl::Effect& effect : impl_->effects) {
        for (const ::Sound& voice : effect.voices) {
            UnloadSoundAlias(voice);
        }
        UnloadSound(effect.sound);
    }
    CloseAudioDevice();
    impl_->ready = false;
}

void SfxBank::play(SfxId id, float pan, float volume)
{
    const auto index = static_cast<size_t>(id);
    if (!impl_->ready || index >= kSfxCount || !(volume > 0.0f)) {
        return;
    }
    if (id == SfxId::StingerRound) {
        const auto now = std::chrono::steady_clock::now();
        if (now < impl_->nextStinger) {
            return;
        }
        impl_->nextStinger = now + kStingerVoiceGap;
    }
    Impl::Effect& effect = impl_->effects[index];
    const ::Sound voice = effect.voices[static_cast<size_t>(effect.next)];
    effect.next = (effect.next + 1) % kVoices;
    SetSoundVolume(voice, std::min(volume, 1.0f));
    // raylib's pan runs from -1 (left) to 1 (right). A NaN would reach the mix unclamped, so it is centred.
    SetSoundPan(voice, std::isfinite(pan) ? std::clamp(pan, 0.0f, 1.0f) * 2.0f - 1.0f : 0.0f);
    PlaySound(voice);
}

} // namespace kr::game
