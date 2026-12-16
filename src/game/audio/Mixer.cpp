// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// ADR-001's own mixer (M6 D18). The main thread posts commands to a single-producer, single-consumer ring; render()
// drains it and mixes the one-shots, the engines and the music, then limits. render() neither allocates nor locks.
#include "game/audio/Mixer.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <optional>
#include <utility>

namespace kr::game {

namespace {

constexpr float kFullScale = 32768.0f;
constexpr int kFadeFrames = kMixRate / 2; // the music's 0.5 s crossfade
constexpr float kMaxRate = 8.0f;
constexpr float kKnee = 0.75f; // the limiter passes samples below this unchanged

// raylib's own pan law (raudio.c's MixAudioFrames), so every effect keeps the level M3 gave it: 1 on its own side, 0
// on the other, 0.6875 each at the centre. `side` is 0 to 1.
float panLevel(float side)
{
    return 0.5f * side * (3.0f - side * side);
}

// The soft limiter: unchanged up to the knee, then a tanh curve that approaches full scale and never passes it.
float limit(float x)
{
    const float a = std::abs(x);
    if (a <= kKnee) {
        return x;
    }
    return std::copysign(kKnee + (1.0f - kKnee) * std::tanh((a - kKnee) / (1.0f - kKnee)), x);
}

// The main thread's values are clamped before they reach the audio thread; a NaN takes `fallback`.
float clamped(float v, float lo, float hi, float fallback)
{
    return std::isnan(v) ? fallback : std::clamp(v, lo, hi);
}

struct Command {
    enum class Kind : uint8_t { Play, Engine, Music, Bus };
    Kind kind = Kind::Play;
    uint8_t index = 0; // the SfxId, the seat, or the MusicTrack (Count: no music)
    EngineVoice voice; // Play: its pan and gain
    MixBus bus;
};

struct OneShot {
    const std::vector<int16_t>* pcm = nullptr; // nullptr: free
    size_t pos = 0;
    float left = 0.0f, right = 0.0f;
    uint32_t order = 0; // the play's number: the lowest is the oldest
};

struct Engine {
    double phase = 0.0; // in the loop's samples
    EngineVoice now, target;
};

struct MusicVoice {
    int track = -1; // -1: none
    size_t frame = 0;
    float gain = 0.0f;
};

} // namespace

struct Mixer::State {
    // Immutable once the device starts.
    std::vector<std::vector<int16_t>> sfx;
    std::vector<int16_t> engineLoop;
    std::vector<MusicBuffer> music;

    // The queue: `tail` is written only by the main thread, `head` only by the audio thread; both only grow, and
    // kCommandCapacity divides 2^32, so `tail - head` is the queue's length across the wrap.
    std::array<Command, kCommandCapacity> ring{};
    std::atomic<uint32_t> head{0}, tail{0}, dropped{0};
    std::optional<Command> pendingMusic, pendingBus; // the main thread's: dropped, for retryPending()

    // The audio thread's alone.
    std::array<OneShot, kOneShotVoices> shots{};
    uint32_t plays = 0;
    std::array<Engine, kEngineVoices> engines{};
    MusicVoice fadingIn, fadingOut; // the track playing (or fading in), and the one it replaced
    MixBus bus;

    bool post(const Command& c)
    {
        const uint32_t t = tail.load(std::memory_order_relaxed);
        if (t - head.load(std::memory_order_acquire) >= kCommandCapacity) {
            dropped.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        ring[t % kCommandCapacity] = c;
        tail.store(t + 1, std::memory_order_release);
        return true;
    }

    // Posts `c`, or keeps it in `pending` for retryPending() when the queue is full.
    void postOrKeep(Command c, std::optional<Command>& pending) // by value: `pending` may hold it
    {
        pending.reset();
        if (!post(c)) {
            pending = c;
        }
    }

    void drain()
    {
        uint32_t h = head.load(std::memory_order_relaxed);
        for (const uint32_t t = tail.load(std::memory_order_acquire); h != t; ++h) {
            apply(ring[h % kCommandCapacity]);
        }
        head.store(h, std::memory_order_release);
    }

    void apply(const Command& c)
    {
        switch (c.kind) {
        case Command::Kind::Play: {
            if (c.index >= sfx.size() || sfx[c.index].empty()) {
                return;
            }
            auto slot = std::find_if(shots.begin(), shots.end(), [](const OneShot& s) { return s.pcm == nullptr; });
            if (slot == shots.end()) {
                slot = std::min_element(shots.begin(), shots.end(),
                                        [](const OneShot& a, const OneShot& b) { return a.order < b.order; });
            }
            *slot = {&sfx[c.index], 0, c.voice.gain * panLevel(1.0f - c.voice.pan),
                     c.voice.gain * panLevel(c.voice.pan), plays++};
            return;
        }
        case Command::Kind::Engine:
            engines[c.index].target = c.voice;
            return;
        case Command::Kind::Music: {
            const int track = c.index < music.size() ? c.index : -1;
            if (track != fadingIn.track) {
                fadingOut = fadingIn; // a third track inside one fade cuts the oldest short
                fadingIn = {track, 0, 0.0f};
            }
            return;
        }
        case Command::Kind::Bus:
            bus = c.bus;
            return;
        }
    }

    void mixShots(float* out, int frames, float level)
    {
        for (OneShot& s : shots) {
            if (s.pcm == nullptr) {
                continue;
            }
            const size_t n = std::min(static_cast<size_t>(frames), s.pcm->size() - s.pos);
            for (size_t f = 0; f < n; ++f) {
                const float v = static_cast<float>((*s.pcm)[s.pos + f]) / kFullScale * level;
                out[2 * f] += v * s.left;
                out[2 * f + 1] += v * s.right;
            }
            s.pos += n;
            if (s.pos >= s.pcm->size()) {
                s.pcm = nullptr;
            }
        }
    }

    // Each voice moves from its last rate, gain and pan to the newest over this buffer: no step, no click.
    void mixEngines(float* out, int frames, float level)
    {
        const auto loopLength = static_cast<double>(engineLoop.size());
        for (Engine& e : engines) {
            const EngineVoice from = e.now;
            e.now = e.target;
            if (engineLoop.empty() || (from.gain == 0.0f && e.target.gain == 0.0f)) {
                continue;
            }
            for (int f = 0; f < frames; ++f) {
                const float t = static_cast<float>(f + 1) / static_cast<float>(frames);
                const float rate = std::lerp(from.rate, e.target.rate, t);
                const float gain = std::lerp(from.gain, e.target.gain, t);
                const float pan = std::lerp(from.pan, e.target.pan, t);
                const auto i = static_cast<size_t>(e.phase);
                const float frac = static_cast<float>(e.phase - static_cast<double>(i));
                const float a = engineLoop[i];
                const float b = engineLoop[(i + 1) % engineLoop.size()];
                const float v = (a + (b - a) * frac) / kFullScale * gain * level;
                out[2 * f] += v * panLevel(1.0f - pan);
                out[2 * f + 1] += v * panLevel(pan);
                e.phase = std::fmod(e.phase + static_cast<double>(rate), loopLength);
            }
        }
    }

    void mixMusic(float* out, int frames, float level)
    {
        constexpr float kStep = 1.0f / kFadeFrames;
        for (int f = 0; f < frames; ++f) {
            fadingIn.gain = std::min(1.0f, fadingIn.gain + kStep);
            fadingOut.gain = std::max(0.0f, fadingOut.gain - kStep);
            for (MusicVoice* m : {&fadingIn, &fadingOut}) {
                if (m->track < 0) {
                    continue;
                }
                const std::vector<int16_t>& s = music[static_cast<size_t>(m->track)].stereo;
                const size_t length = s.size() / 2;
                if (length == 0) {
                    continue;
                }
                const float g = m->gain * level / kFullScale;
                out[2 * f] += static_cast<float>(s[2 * m->frame]) * g;
                out[2 * f + 1] += static_cast<float>(s[2 * m->frame + 1]) * g;
                m->frame = (m->frame + 1) % length;
            }
        }
    }
};

Mixer::Mixer() : state_(std::make_unique<State>()) {}

Mixer::~Mixer() = default;

void Mixer::load(std::vector<std::vector<int16_t>> sfx, std::vector<int16_t> engineLoop, std::vector<MusicBuffer> music)
{
    state_->sfx = std::move(sfx);
    state_->engineLoop = std::move(engineLoop);
    state_->music = std::move(music);
}

void Mixer::play(SfxId id, float pan, float gain)
{
    Command c;
    c.kind = Command::Kind::Play;
    c.index = static_cast<uint8_t>(id);
    c.voice = {1.0f, clamped(gain, 0.0f, 1.0f, 0.0f), clamped(pan, 0.0f, 1.0f, 0.5f)};
    if (c.voice.gain > 0.0f) {
        state_->post(c);
    }
}

void Mixer::setEngine(uint8_t seat, EngineVoice v)
{
    if (seat >= kEngineVoices) {
        return;
    }
    Command c;
    c.kind = Command::Kind::Engine;
    c.index = seat;
    c.voice = {clamped(v.rate, 0.0f, kMaxRate, 1.0f), clamped(v.gain, 0.0f, 1.0f, 0.0f),
               clamped(v.pan, 0.0f, 1.0f, 0.5f)};
    state_->post(c);
}

void Mixer::setMusic(std::optional<MusicTrack> t)
{
    Command c;
    c.kind = Command::Kind::Music;
    c.index = static_cast<uint8_t>(t.value_or(MusicTrack::Count));
    state_->postOrKeep(c, state_->pendingMusic);
}

void Mixer::setBus(MixBus b)
{
    Command c;
    c.kind = Command::Kind::Bus;
    c.bus = {clamped(b.master, 0.0f, 1.0f, 0.0f), clamped(b.effects, 0.0f, 1.0f, 0.0f),
             clamped(b.music, 0.0f, 1.0f, 0.0f)};
    state_->postOrKeep(c, state_->pendingBus);
}

void Mixer::retryPending()
{
    for (std::optional<Command>* const pending : {&state_->pendingMusic, &state_->pendingBus}) {
        if (*pending) {
            state_->postOrKeep(**pending, *pending);
        }
    }
}

void Mixer::render(float* interleaved, int frames)
{
    if (interleaved == nullptr || frames <= 0) {
        return;
    }
    State& s = *state_;
    s.drain();
    std::fill_n(interleaved, 2 * static_cast<size_t>(frames), 0.0f);
    const float effects = s.bus.master * s.bus.effects;
    s.mixShots(interleaved, frames, effects);
    s.mixEngines(interleaved, frames, effects);
    s.mixMusic(interleaved, frames, s.bus.master * s.bus.music);
    for (float* x = interleaved; x != interleaved + 2 * static_cast<ptrdiff_t>(frames); ++x) {
        *x = limit(*x);
    }
}

uint32_t Mixer::droppedCommands() const
{
    return state_->dropped.load(std::memory_order_relaxed);
}

} // namespace kr::game
