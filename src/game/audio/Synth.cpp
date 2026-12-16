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
// The menu's sounds stay at half scale or under; the Sentry's round, 6 a second, sits under the Stinger's.
constexpr std::array<float, kSfxCount> kPeaks{0.7f,  0.85f, 0.6f,  0.85f, 0.45f, 0.6f,  0.65f, 0.7f, 0.85f,
                                              0.55f, 0.6f,  0.7f,  0.9f,  0.6f,  0.6f,  0.8f,  0.6f, 0.7f,
                                              0.38f, 0.55f, 0.55f, 0.7f,  0.3f,  0.45f, 0.4f};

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
    Osc a, b, c;
    Lowpass lp, lq;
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
    case SfxId::ShellLob: // the Boomer's mortar: a hollow thump, then a thin whistle climbing as the shell rises
        fill(out, rate, [&](float t) {
            const float thump = a(70.0f + 100.0f * std::exp(-t / 0.03f), rate) * std::exp(-t / 0.05f);
            const float puff = 2.0f * lq(lp(noise(), 300.0f, rate), 300.0f, rate) * std::exp(-t / 0.04f);
            const float u = t - 0.1f;
            return thump + puff + 0.25f * b(900.0f + 2200.0f * std::max(u, 0.0f), rate) * env(u, 0.05f, 0.5f);
        });
        break;
    case SfxId::ShellBlast: // the Boomer's shell: a crack, a deep whump that drops away, and a dark body that rolls
        fill(out, rate, [&](float t) {
            const float crack = noise();
            const float cutoff = 420.0f - 250.0f * t;
            const float body = 7.0f * lq(lp(crack, cutoff, rate), cutoff, rate) * std::exp(-t * 3.0f);
            const float whump = 1.6f * a(35.0f + 75.0f * std::exp(-t / 0.08f), rate) * std::exp(-t * 3.5f);
            const float roll = 1.0f + 0.35f * std::sin(kTwoPi * 6.0f * t);
            return (body + whump) * roll + 0.6f * crack * std::exp(-t * 120.0f);
        });
        break;
    case SfxId::FrostShot: // an icy chirp falling from high, a fifth above it, and a tick of frost
        fill(out, rate, [&](float t) {
            const float hz = 900.0f + 3200.0f * std::exp(-t / 0.12f);
            const float n = noise();
            return (0.6f * a(hz, rate) + 0.4f * b(1.5f * hz, rate)) * env(t, 0.002f, 0.08f) +
                   0.3f * (n - lp(n, 6000.0f, rate)) * std::exp(-t * 60.0f) +
                   0.2f * tone(5200.0f, t) * std::exp(-t * 30.0f);
        });
        break;
    case SfxId::Freeze: { // ice closing round a kart: a hiss of frost, then a swelling glassy shimmer that crackles
        float click = 0.0f;
        fill(out, rate, [&](float t) {
            const float swell = t < 0.25f ? t / 0.25f : std::exp(-(t - 0.25f) / 0.18f);
            const float shimmer = tone(2637.0f, t) + 0.8f * tone(3511.0f, t) * (0.6f + 0.4f * tone(7.0f, t)) +
                                  0.7f * tone(4219.0f, t) + 0.5f * tone(5279.0f, t);
            click = click * 0.9f + (noise() > 0.985f ? 1.0f : 0.0f);
            const float n = noise();
            const float frost = n - lp(n, 5000.0f, rate);
            return 0.35f * shimmer * swell + 0.7f * frost * (0.5f * std::exp(-t * 25.0f) + click * swell);
        });
        break;
    }
    case SfxId::Shatter: // a frozen kart breaking: a sharp crack and a thud, then shards ringing out one by one
        fill(out, rate, [&](float t) {
            constexpr std::array<float, 8> at{0.0f, 0.03f, 0.07f, 0.12f, 0.18f, 0.26f, 0.35f, 0.47f};
            constexpr std::array<float, 8> hz{2900.0f, 4100.0f, 3300.0f, 5100.0f, 3700.0f, 4600.0f, 3100.0f, 5600.0f};
            const float n = noise();
            float s = 1.2f * (n - lp(n, 2000.0f, rate)) * std::exp(-t * 30.0f) +
                      0.6f * a(140.0f, rate) * std::exp(-t * 25.0f);
            for (size_t k = 0; k < at.size(); ++k) {
                const float u = t - at[k];
                s += (0.8f - 0.07f * static_cast<float>(k)) * tone(hz[k], u) * env(u, 0.001f, 0.06f);
            }
            return s;
        });
        break;
    case SfxId::OverdriveOn: // a supercharger spinning up: a squared whine rising four octaves, and rushing air
        fill(out, rate, [&](float t) {
            const float hz = 110.0f * std::exp2(t / 0.2f);
            const float level = std::min(1.0f, t / 0.02f) * (0.6f + 0.6f * t) * std::min(1.0f, (0.7f - t) / 0.12f);
            const float air = 1.5f * t * lq(noise(), 300.0f + 2500.0f * t, rate);
            return level * (std::tanh(2.5f * a(hz, rate)) + 0.4f * b(1.5f * hz, rate)) + air;
        });
        break;
    case SfxId::SentryDeploy: // the turret unfolding: a clunk as it lands, a ratcheting servo whir, then a lock click
        fill(out, rate, [&](float t) {
            const float n = noise();
            const float clunk =
                a(95.0f, rate) * std::exp(-t * 30.0f) + 0.8f * lp(n, 1200.0f, rate) * std::exp(-t * 40.0f);
            const float u = t - 0.07f;
            const float gate = std::clamp(std::min(u, 0.26f - u) / 0.01f, 0.0f, 1.0f);
            const float servo =
                0.35f * std::tanh(3.0f * b(260.0f + 500.0f * u, rate)) * (0.6f + 0.4f * tone(32.0f, u)) * gate;
            const float v = t - 0.37f;
            const float lock =
                (n - lq(n, 3000.0f, rate)) * env(v, 0.0005f, 0.003f) + c(2200.0f, rate) * env(v, 0.0005f, 0.015f);
            return clunk + servo + 0.9f * lock;
        });
        break;
    case SfxId::SentryRound: // the turret's round: a dry, ring-modulated blip, lower and softer than the Stinger's
        fill(out, rate, [&](float t) {
            return a(1500.0f - 6000.0f * t, rate) * b(470.0f, rate) * std::exp(-t * 60.0f) +
                   0.25f * noise() * std::exp(-t * 400.0f);
        });
        break;
    case SfxId::PadLaunch: // a jump pad: a springy boing that wobbles as it climbs three octaves, and a puff of air
        fill(out, rate, [&](float t) {
            const float wobble = 1.0f + 0.08f * std::sin(kTwoPi * 18.0f * t) * std::exp(-t * 6.0f);
            return a(180.0f * std::exp2(t / 0.15f) * wobble, rate) * env(t, 0.004f, 0.22f) +
                   0.5f * lp(noise(), 800.0f + 5000.0f * t, rate) * env(t, 0.03f, 0.12f);
        });
        break;
    case SfxId::Teleport: // a warp: two near-unison tones phasing as their pitch arches up and back down
        fill(out, rate, [&](float t) {
            const float arch = std::sin(kTwoPi * 0.5f * t / 0.6f);
            const float hz = 300.0f + 1500.0f * arch;
            const float level = std::min({1.0f, t / 0.003f, (0.6f - t) / 0.1f}) * (0.35f + 0.65f * arch);
            return level * (0.5f * a(hz, rate) + 0.5f * b(hz * 1.007f, rate) + 0.2f * c(hz * 2.5f, rate));
        });
        break;
    case SfxId::LavaHiss: { // a kart in the lava: a long sizzle with popping crackles and a low bubbling
        float pop = 0.0f;
        fill(out, rate, [&](float t) {
            const float n = noise();
            const float sizzle = (n - lp(n, 3000.0f, rate)) * std::min(1.0f, t / 0.01f) * std::exp(-t / 0.5f);
            pop = pop * 0.92f + (noise() > 0.996f ? 1.0f : 0.0f);
            const float bubble = 0.3f * a(150.0f + 80.0f * std::sin(kTwoPi * 9.0f * t), rate) * std::exp(-t * 3.0f);
            return sizzle + 0.8f * pop * n + bubble;
        });
        break;
    }
    case SfxId::UiMove: // the menu's focus moving: a soft, short tick
        fill(out, rate, [](float t) { return (tone(1800.0f, t) + 0.3f * tone(3600.0f, t)) * env(t, 0.001f, 0.012f); });
        break;
    case SfxId::UiSelect: // confirming: two quick notes up a fifth, G5 then D6
        fill(out, rate, [](float t) {
            const float u = t - 0.055f;
            return (tone(784.0f, t) + 0.2f * tone(1568.0f, t)) * env(t, 0.002f, 0.035f) +
                   (tone(1174.7f, u) + 0.2f * tone(2349.3f, u)) * env(u, 0.002f, 0.05f);
        });
        break;
    case SfxId::UiBack: // going back: two softer notes down a fourth, E5 then A4
        fill(out, rate, [](float t) {
            const float u = t - 0.045f;
            return tone(659.3f, t) * env(t, 0.002f, 0.03f) + tone(440.0f, u) * env(u, 0.002f, 0.045f);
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

std::vector<int16_t> synthEngineLoop(int sampleRate)
{
    if (sampleRate <= 0) {
        return {};
    }
    // Half a second holding whole cycles of each oscillator: 40 of the firing buzz (80 Hz, so the mixer's rates 0.6 to
    // 1.8 run from a 48 Hz idle to 144 Hz) and 41 of a squarer second one, which beats against it at 2 Hz: the engine's
    // lope. Phases come from integer cycle counts, so the loop is periodic at any rate.
    const auto n = static_cast<uint64_t>(sampleRate / 2);
    constexpr uint64_t kFiring = 40, kSecond = 41;
    const auto phase = [n](uint64_t cycles, uint64_t i) {
        return kTwoPi * static_cast<float>(cycles * i % n) / static_cast<float>(n);
    };
    // A little low-passed noise for the rumble. The filter runs round the loop once before it is kept, so its end
    // meets its start.
    std::vector<float> noise(n), rumble(n);
    Noise white{core::Rng(0xe6e1, 0x5f)};
    for (float& x : noise) {
        x = white();
    }
    Lowpass lp;
    for (int pass = 0; pass < 2; ++pass) {
        for (uint64_t i = 0; i < n; ++i) {
            rumble[i] = lp(noise[i], 700.0f, static_cast<float>(sampleRate));
        }
    }
    std::vector<float> loop(n);
    float maxAbs = 1e-6f;
    for (uint64_t i = 0; i < n; ++i) {
        float buzz = 0.0f; // a saw's first 8 harmonics
        for (uint64_t h = 1; h <= 8; ++h) {
            buzz += std::sin(phase(h * kFiring, i)) / static_cast<float>(h);
        }
        const float firing = 0.5f + 0.5f * std::cos(phase(kFiring, i));
        const float second = std::sin(phase(kSecond, i)) + std::sin(phase(3 * kSecond, i)) / 3.0f;
        loop[i] = std::tanh(1.8f * (0.55f * buzz * (0.7f + 0.3f * firing) + 0.3f * second + 0.5f * rumble[i] * firing));
        maxAbs = std::max(maxAbs, std::fabs(loop[i]));
    }
    std::vector<int16_t> pcm(n);
    for (uint64_t i = 0; i < n; ++i) {
        pcm[i] = static_cast<int16_t>(std::lround(loop[i] * 0.8f * 32767.0f / maxAbs));
    }
    return pcm;
}

} // namespace kr::game
