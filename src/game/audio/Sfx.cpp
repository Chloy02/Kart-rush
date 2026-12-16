// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/audio/Sfx.hpp"

#include "core/Log.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <raylib.h>
#include <utility>
#include <vector>

namespace kr::game {

namespace {

constexpr float kSilentBeyondM = 80.0f;
constexpr auto kStingerVoiceGap = std::chrono::milliseconds(50); // 3 ticks at 60 Hz; the Sentry's rounds the same
constexpr long long kMusicBudgetMs = 300;                        // D19: the three tracks' synthesis at start-up
// raylib scales a centred stream by its pan law's 0.6875 per channel (raudio.c's MixAudioFrames); the stream's volume
// undoes that, so the Mixer's output, levels and limiter included, reaches the device as it is.
constexpr float kStreamVolume = 1.0f / 0.6875f;

// raylib's AudioCallback has no user-data pointer (ADR-001), so this stands in for it: one SfxBank at a time. Set
// before the stream plays, cleared after the stream is unloaded.
std::atomic<Mixer*> gMixer{nullptr};

// The device's thread (rule P3 as amended by D18): only Mixer::render, which neither allocates nor locks.
void fillStream(void* buffer, unsigned int frames)
{
    auto* const out = static_cast<float*>(buffer);
    if (Mixer* const mixer = gMixer.load(std::memory_order_acquire); mixer != nullptr) {
        mixer->render(out, static_cast<int>(frames));
    } else {
        std::fill_n(out, 2 * static_cast<size_t>(frames), 0.0f);
    }
}

} // namespace

struct SfxBank::Impl {
    Mixer mixer;
    ::AudioStream stream{};
    std::chrono::steady_clock::time_point nextStinger{}, nextSentry{};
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
    const auto start = std::chrono::steady_clock::now();
    std::vector<std::vector<int16_t>> sfx;
    for (int i = 0; i < kSfxCount; ++i) {
        sfx.push_back(synth(static_cast<SfxId>(i), kMixRate));
    }
    std::vector<MusicBuffer> music;
    const auto musicStart = std::chrono::steady_clock::now();
    for (int t = 0; t < static_cast<int>(MusicTrack::Count); ++t) {
        const auto trackStart = std::chrono::steady_clock::now();
        music.push_back(composeTrack(static_cast<MusicTrack>(t), kMixRate));
        KR_LOG_INFO("music: track %d composed in %lld ms", t,
                    static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                               std::chrono::steady_clock::now() - trackStart)
                                               .count()));
    }
    const long long musicMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - musicStart).count();
    if (musicMs > kMusicBudgetMs) {
        KR_LOG_WARN("music: composed in %lld ms, over D19's %lld ms budget", musicMs, kMusicBudgetMs);
    } else {
        KR_LOG_INFO("music: composed in %lld ms (D19's budget: %lld ms)", musicMs, kMusicBudgetMs);
    }
    impl_->mixer.load(std::move(sfx), synthEngineLoop(kMixRate), std::move(music));
    const auto synthMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();

    impl_->stream = LoadAudioStream(kMixRate, 32, 2); // 32-bit float, stereo: Mixer::render's format
    if (!IsAudioStreamValid(impl_->stream)) {
        KR_LOG_WARN("no audio stream: the game runs silent");
        CloseAudioDevice();
        return false;
    }
    gMixer.store(&impl_->mixer, std::memory_order_release);
    SetAudioStreamCallback(impl_->stream, fillStream);
    SetAudioStreamVolume(impl_->stream, kStreamVolume);
    PlayAudioStream(impl_->stream);
    impl_->ready = true;
    KR_LOG_INFO("sound: %d effects, %d engine voices, %d tracks, synthesised in %lld ms", kSfxCount, kEngineVoices,
                static_cast<int>(MusicTrack::Count), static_cast<long long>(synthMs));
    return true;
}

void SfxBank::shutdown()
{
    if (!impl_->ready) {
        return;
    }
    StopAudioStream(impl_->stream);
    UnloadAudioStream(impl_->stream); // under raylib's lock: the device's thread no longer calls fillStream after it
    gMixer.store(nullptr, std::memory_order_release);
    CloseAudioDevice();
    impl_->ready = false;
}

void SfxBank::play(SfxId id, float pan, float volume)
{
    if (!impl_->ready || static_cast<size_t>(id) >= kSfxCount || !(volume > 0.0f)) {
        return;
    }
    if (id == SfxId::StingerRound || id == SfxId::SentryRound) { // rapid fire: at most one voice per 50 ms each
        auto& next = id == SfxId::StingerRound ? impl_->nextStinger : impl_->nextSentry;
        const auto now = std::chrono::steady_clock::now();
        if (now < next) {
            return;
        }
        next = now + kStingerVoiceGap;
    }
    impl_->mixer.play(id, pan, std::min(volume, 1.0f)); // the Mixer centres a NaN pan
}

void SfxBank::setEngine(uint8_t seat, EngineVoice v)
{
    if (impl_->ready) {
        impl_->mixer.setEngine(seat, v);
    }
}

void SfxBank::setMusic(std::optional<MusicTrack> t)
{
    if (impl_->ready) {
        impl_->mixer.setMusic(t);
    }
}

void SfxBank::setBus(MixBus b)
{
    if (impl_->ready) {
        impl_->mixer.setBus(b);
    }
}

void SfxBank::update()
{
    if (impl_->ready) {
        impl_->mixer.retryPending();
    }
}

} // namespace kr::game
