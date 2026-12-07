// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Every effect is a few oscillators, filtered noise and decaying envelopes, mixed in float, scaled to its peak and
// faded out over its last 5 ms. Original recipes; HillRush's toolkit (src/game/Audio.cpp) is the model for the method.
#include "game/audio/Synth.hpp"

#include "core/Rng.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>

namespace kr::game {

namespace {

constexpr float kTwoPi = 6.28318531f;

// Each effect's peak, as a fraction of full scale, indexed by SfxId: how loud it is against the others.
constexpr std::array<float, kSfxCount> kPeaks{0.7f, 0.85f, 0.6f, 0.85f, 0.45f, 0.6f, 0.65f, 0.7f, 0.85f, 0.55f, 0.6f};

// Rises linearly over `attack` seconds, then decays by e every `decay` seconds; 0 before t = 0.
float env(float t, float attack, float decay)
{
    if (t < 0.0f) {
        return 0.0f;
    }
    return t < attack ? t / attack : std::exp(-(t - attack) / decay);
}

float tone(float hz, float t)
{
    return std::sin(kTwoPi * hz * t);
}

// A sine whose frequency may change every sample (a sweep) without a jump in phase.
struct Osc {
    float phase = 0.0f;
    float operator()(float hz, float rate)
    {
        phase += hz / rate;
        phase -= std::floor(phase);
        return std::sin(kTwoPi * phase);
    }
};

// One pole, its cutoff in Hz.
struct Lowpass {
    float y = 0.0f;
    float operator()(float x, float hz, float rate)
    {
        y += (1.0f - std::exp(-kTwoPi * hz / rate)) * (x - y);
        return y;
    }
};

// White noise in [-1, 1) from a fixed seed, so that an effect is the same every time.
struct Noise {
    core::Rng rng;
    float operator()() { return rng.nextFloat01() * 2.0f - 1.0f; }
};

template <class Sample> void fill(std::vector<float>& out, float rate, Sample sample)
{
    for (size_t i = 0; i < out.size(); ++i) {
        out[i] = sample(static_cast<float>(i) / rate);
    }
}

void render(SfxId id, std::vector<float>& out, float rate)
{
    Osc a, b;
    Lowpass lp;
    Noise noise{core::Rng(static_cast<uint64_t>(id) + 1, 0x5f)};
    switch (id) {
    case SfxId::RocketLaunch: // an ignition thump, then a hiss that brightens as the rocket leaves
        fill(out, rate, [&](float t) {
            const float hiss = 3.0f * lp(noise(), 600.0f + 13000.0f * t, rate) * env(t, 0.03f, 0.18f);
            return hiss + 0.9f * a(130.0f - 150.0f * t, rate) * std::exp(-t * 16.0f);
        });
        break;
    case SfxId::Explosion: // a crack, a rumbling body that darkens, and a falling thump under it
        fill(out, rate, [&](float t) {
            const float crack = noise();
            const float body = 5.0f * lp(crack, 900.0f - 700.0f * t, rate) * std::exp(-t * 4.5f);
            return body + 1.3f * a(75.0f - 40.0f * t, rate) * std::exp(-t * 6.0f) + 0.5f * crack * std::exp(-t * 35.0f);
        });
        break;
    case SfxId::MineDrop: // a small metal case landing: inharmonic ringing, a thud and a click
        fill(out, rate, [&](float t) {
            const float ring =
                (tone(610.0f, t) + 0.7f * tone(1430.0f, t) + 0.4f * tone(2270.0f, t)) * std::exp(-t * 28.0f);
            return 0.5f * ring + a(150.0f - 200.0f * t, rate) * std::exp(-t * 35.0f) +
                   0.5f * noise() * std::exp(-t * 250.0f);
        });
        break;
    case SfxId::MineBlast: // deeper and longer than a rocket's
        fill(out, rate, [&](float t) {
            const float crack = noise();
            const float body = 6.0f * lp(crack, 600.0f - 400.0f * t, rate) * std::exp(-t * 3.0f);
            return body + 1.5f * a(55.0f - 25.0f * t, rate) * std::exp(-t * 3.5f) + 0.6f * crack * std::exp(-t * 30.0f);
        });
        break;
    case SfxId::StingerRound: // a short falling zap, softly squared, with a tick of noise
        fill(out, rate, [&](float t) {
            return std::tanh(3.0f * a(2200.0f - 18000.0f * t, rate)) * std::exp(-t * 55.0f) +
                   0.3f * noise() * std::exp(-t * 300.0f);
        });
        break;
    case SfxId::Pickup: // the supply crystal's two-note chime, each note with a bell's inharmonic partial
        fill(out, rate, [](float t) {
            const float first = (tone(880.0f, t) + 0.4f * tone(2428.8f, t)) * env(t, 0.003f, 0.1f);
            const float u = t - 0.08f;
            return first + (tone(1318.5f, u) + 0.4f * tone(3639.1f, u)) * env(u, 0.003f, 0.14f);
        });
        break;
    case SfxId::SpikeOn: // the spiked hoop snapping out: a rising metallic sweep over a burst of bright noise
        fill(out, rate, [&](float t) {
            const float hz = 300.0f + 3000.0f * t;
            const float metal = a(hz, rate) * b(2.41f * hz, rate) * env(t, 0.01f, 0.15f);
            const float n = noise();
            return metal + 0.6f * (n - lp(n, 3000.0f, rate)) * std::exp(-t * 25.0f);
        });
        break;
    case SfxId::Hit: // a dull thud
        fill(out, rate, [&](float t) {
            return a(200.0f - 900.0f * t, rate) * std::exp(-t * 35.0f) +
                   2.0f * lp(noise(), 1500.0f, rate) * std::exp(-t * 60.0f);
        });
        break;
    case SfxId::Wreck: // a crash: noise and a thump, the chassis clanking, then debris
        fill(out, rate, [&](float t) {
            const float crash = 4.0f * lp(noise(), 2500.0f - 1800.0f * t, rate) * std::exp(-t * 4.0f);
            const float clank =
                (tone(410.0f, t) + 0.8f * tone(690.0f, t) + 0.6f * tone(1010.0f, t)) * std::exp(-t * 9.0f);
            const float u = t - 0.25f;
            const float debris = (tone(830.0f, u) + tone(1270.0f, u)) * env(u, 0.002f, 0.06f);
            return crash + 1.2f * a(90.0f - 50.0f * t, rate) * std::exp(-t * 7.0f) + 0.35f * clank + 0.25f * debris;
        });
        break;
    case SfxId::Respawn: // three rising notes, C5 G5 C6
        fill(out, rate, [](float t) {
            constexpr std::array<float, 3> notes{523.25f, 783.99f, 1046.5f};
            float s = 0.0f;
            for (size_t k = 0; k < notes.size(); ++k) {
                const float u = t - 0.09f * static_cast<float>(k);
                s += (tone(notes[k], u) + 0.25f * tone(3.0f * notes[k], u)) * env(u, 0.005f, k == 2 ? 0.25f : 0.12f);
            }
            return s;
        });
        break;
    case SfxId::MatchEnd: // a short brassy fanfare, G4 C5 E5 G5, the last held
        fill(out, rate, [](float t) {
            constexpr std::array<float, 4> notes{392.0f, 523.25f, 659.25f, 783.99f};
            float s = 0.0f;
            for (size_t k = 0; k < notes.size(); ++k) {
                const float u = t - 0.13f * static_cast<float>(k);
                float saw = 0.0f;
                for (int h = 1; h <= 4; ++h) {
                    saw += tone(notes[k] * static_cast<float>(h), u) / static_cast<float>(h);
                }
                s += saw * env(u, 0.015f, k == 3 ? 0.45f : 0.16f);
            }
            return s;
        });
        break;
    }
}

} // namespace

std::vector<int16_t> synth(SfxId id, int sampleRate)
{
    const auto index = static_cast<size_t>(id);
    if (index >= kSfxCount || sampleRate <= 0) {
        return {};
    }
    std::vector<float> buffer(static_cast<size_t>(sampleRate) * kSfxMilliseconds[index] / 1000);
    render(id, buffer, static_cast<float>(sampleRate));
    float maxAbs = 1e-6f;
    for (const float s : buffer) {
        assert(std::isfinite(s));
        maxAbs = std::max(maxAbs, std::fabs(s));
    }
    const float scale = kPeaks[index] * 32767.0f / maxAbs;
    const size_t fade = std::max<size_t>(1, static_cast<size_t>(sampleRate) / 200); // 5 ms: no click at the end
    std::vector<int16_t> pcm(buffer.size());
    for (size_t i = 0; i < buffer.size(); ++i) {
        const float tail = std::min(1.0f, static_cast<float>(buffer.size() - 1 - i) / static_cast<float>(fade));
        pcm[i] = static_cast<int16_t>(std::lround(buffer[i] * scale * tail));
    }
    return pcm;
}

} // namespace kr::game
