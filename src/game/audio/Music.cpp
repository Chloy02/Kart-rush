// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The music (M6 D19): a small sequencer and the tracks composed for Kart Rush, here, in code. Every note, chord and
// drum pattern below is original to this project (ADR-007); nothing is transcribed from or styled on another work.
//
// How a track is written: each part (lead, arpeggio, pad, bass, drums) has patterns, written as text one step per
// token, and a form that strings the patterns into the loop. Tokens: a note ("C5", "F#4", "Bb2"); a chord for the pad
// ("Dm", "FM7", "Cs4": root and quality, voiced inside one octave); drum hits ("k" kick, "s" snare, "h" hat, "o" open
// hat, "c" crash, combined as "kh"); "-" holds the note before; "." is a rest; "|" marks a bar and is skipped. A form
// is one letter per pattern use (A is the first pattern) and "." for a silent bar.
//
// How it sounds: every distinct note is rendered once by its instrument (oscillators, envelope, filter), cached, and
// added into the loop wherever it falls; a ping-pong echo follows. Whatever rings past the loop's end (a release, a
// crash, an echo) wraps round to its start, so the loop joins seamlessly. A malformed score gives an empty buffer,
// which the tests catch.
#include "game/audio/Music.hpp"

#include "core/Rng.hpp"
#include "sim/world/Arenas.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <map>
#include <string_view>
#include <tuple>
#include <vector>

namespace kr::game {

namespace {

constexpr float kTwoPi = 6.28318531f;
constexpr float kPeak = 0.85f; // of full scale, after normalising
constexpr int kPadLowest = 55; // G3: a chord's notes are voiced from here up to an octave above

// ---- Instruments ----

enum class Waveform : uint8_t { Sine, Saw, Square, Drums };

// An instrument. Seconds for the envelope (a linear attack, an exponential decay to `sustain`, a linear release);
// `cutoffHz` for a two-pole low-pass (0: none); `detune`, a fraction, adds a second oscillator that sharp; `vibrato`,
// a fraction of the pitch at 5.5 Hz, fades in from 0.15 s. Each tonal patch is filtered or pure enough to leave
// nothing in the top of the band, so it renders at the rate / `divisor` and is stretched back linearly (the stretch's
// images sit near 20 kHz, 50 dB down): the start-up budget (D19) is spent where it is heard.
struct Patch {
    Waveform wave;
    float attack, decay, sustain, release, cutoffHz, detune, vibrato;
    size_t divisor = 1;
};

constexpr Patch kBass{Waveform::Sine, 0.004f, 0.25f, 0.6f, 0.05f, 0.0f, 0.0f, 0.0f, 4};
constexpr Patch kPad{Waveform::Saw, 0.18f, 0.6f, 0.75f, 0.3f, 1300.0f, 0.006f, 0.0f, 4};
constexpr Patch kSawLead{Waveform::Saw, 0.008f, 0.15f, 0.6f, 0.12f, 3000.0f, 0.004f, 0.006f, 2};
constexpr Patch kSquareLead{Waveform::Square, 0.006f, 0.12f, 0.55f, 0.1f, 2600.0f, 0.0f, 0.005f, 2};
constexpr Patch kPluck{Waveform::Square, 0.002f, 0.07f, 0.0f, 0.05f, 2200.0f, 0.0f, 0.0f, 2};
constexpr Patch kDrumKit{Waveform::Drums, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};

// A naive saw or square jumps once a cycle, which aliases; PolyBLEP rounds the jump off over one sample each side.
float polyBlep(float t, float dt)
{
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1.0f;
    }
    if (t > 1.0f - dt) {
        t = (t - 1.0f) / dt;
        return t * t + t + t + 1.0f;
    }
    return 0.0f;
}

// sin(2 pi p) for p in [0, 1), within 0.1%: a parabola, refined. Cheaper than std::sin, which matters at 44.1 kHz.
float fastSin(float p)
{
    const float x = p < 0.5f ? p : p - 1.0f;
    const float y = 8.0f * x - 16.0f * x * std::fabs(x);
    return 0.225f * (y * std::fabs(y) - y) + y;
}

float wrap(float p) // for p >= 0; truncation, because std::floor is a call without SSE4.1
{
    return p - static_cast<float>(static_cast<int>(p));
}

float oscillator(Waveform wave, float phase, float dt)
{
    switch (wave) {
    case Waveform::Saw:
        return 2.0f * phase - 1.0f - polyBlep(phase, dt);
    case Waveform::Square: {
        const float half = phase < 0.5f ? phase + 0.5f : phase - 0.5f;
        return (phase < 0.5f ? 1.0f : -1.0f) + polyBlep(phase, dt) - polyBlep(half, dt);
    }
    case Waveform::Sine: { // with a little second and third harmonic, so a low bass still speaks on small speakers
        static const std::array<float, 1025> kCycle = [] { // one cycle, and its first sample again at the end
            std::array<float, 1025> cycle{};
            for (size_t i = 0; i < cycle.size(); ++i) {
                const float p = static_cast<float>(i) / 1024.0f;
                cycle[i] = fastSin(wrap(p)) + 0.3f * fastSin(wrap(2.0f * p)) + 0.12f * fastSin(wrap(3.0f * p));
            }
            return cycle;
        }();
        const float x = phase * 1024.0f;
        const auto i = static_cast<size_t>(x);
        return kCycle[i] + (x - static_cast<float>(i)) * (kCycle[i + 1] - kCycle[i]);
    }
    case Waveform::Drums:
        break;
    }
    return 0.0f;
}

// One note at `hz`, held `hold` frames and then released: mono, as long as it rings.
std::vector<float> renderNote(const Patch& p, float hz, size_t hold, float rate)
{
    const auto release = static_cast<size_t>(p.release * rate);
    std::vector<float> out(hold + release);
    const auto attack = static_cast<size_t>(p.attack * rate);
    const auto vibratoFrom = static_cast<size_t>(0.15f * rate);
    const float decayStep = std::exp(-1.0f / (p.decay * rate));
    const float k = p.cutoffHz > 0.0f ? 1.0f - std::exp(-kTwoPi * p.cutoffHz / rate) : 1.0f;
    const float dt0 = hz / rate, lfoStep = 5.5f / rate, vibratoRamp = p.vibrato / (0.25f * rate);
    const float releaseStep = release > 0 ? 1.0f / static_cast<float>(release) : 0.0f;
    float phase = 0.0f, phase2 = 0.0f, lfo = 0.0f, lp1 = 0.0f, lp2 = 0.0f, fall = 1.0f, level = 0.0f;
    for (size_t i = 0; i < out.size(); ++i) {
        if (i < hold) {
            level =
                i < attack ? static_cast<float>(i) / static_cast<float>(attack) : p.sustain + (1.0f - p.sustain) * fall;
            fall *= i < attack ? 1.0f : decayStep;
        }
        const float env = i < hold ? level : level * (1.0f - static_cast<float>(i - hold) * releaseStep);
        float dt = dt0;
        if (p.vibrato > 0.0f && i > vibratoFrom) {
            const float depth = std::min(p.vibrato, vibratoRamp * static_cast<float>(i - vibratoFrom));
            dt *= 1.0f + depth * fastSin(lfo);
            lfo = wrap(lfo + lfoStep);
        }
        float s = oscillator(p.wave, phase, dt);
        if (p.detune > 0.0f) {
            const float dt2 = dt * (1.0f + p.detune);
            s = 0.5f * (s + oscillator(p.wave, phase2, dt2));
            phase2 += dt2;
            phase2 -= phase2 >= 1.0f ? 1.0f : 0.0f;
        }
        phase += dt;
        phase -= phase >= 1.0f ? 1.0f : 0.0f;
        lp1 += k * (s - lp1);
        lp2 += k * (lp1 - lp2);
        out[i] = lp2 * env;
    }
    return out;
}

// renderNote at the rate / the patch's divisor, stretched back to `rate` by linear interpolation.
std::vector<float> renderSoftNote(const Patch& p, float hz, size_t hold, float rate)
{
    const size_t d = p.divisor;
    if (d <= 1) {
        return renderNote(p, hz, hold, rate);
    }
    const std::vector<float> low = renderNote(p, hz, hold / d + 1, rate / static_cast<float>(d));
    std::vector<float> out((low.size() - 1) * d);
    for (size_t k = 0; k + 1 < low.size(); ++k) {
        const float step = (low[k + 1] - low[k]) / static_cast<float>(d);
        for (size_t r = 0; r < d; ++r) {
            out[k * d + r] = low[k] + step * static_cast<float>(r);
        }
    }
    return out;
}

enum Drum : uint8_t { Kick, Snare, Hat, OpenHat, Crash, kDrums };
constexpr std::array<float, kDrums> kDrumGain{1.0f, 0.75f, 0.22f, 0.22f, 0.3f};
constexpr std::array<float, kDrums> kDrumPan{0.5f, 0.47f, 0.62f, 0.62f, 0.38f};
constexpr std::array<float, kDrums> kDrumSeconds{0.4f, 0.3f, 0.1f, 0.5f, 2.0f};

// One drum hit: a pitched thump for the kick, filtered noise for the rest. The same every time, like a sampled kit.
std::vector<float> renderDrum(Drum d, float rate)
{
    std::vector<float> out(static_cast<size_t>(kDrumSeconds[d] * rate));
    core::Rng rng(0x6b617274u + d, 0x6d75u);
    const auto lowpassK = [rate](float hz) { return 1.0f - std::exp(-kTwoPi * hz / rate); };
    const float kHigh = lowpassK(d == Snare ? 1800.0f : d == Crash ? 4000.0f : 7000.0f);
    float phase = 0.0f, low = 0.0f;
    for (size_t i = 0; i < out.size(); ++i) {
        const float t = static_cast<float>(i) / rate;
        const float noise = rng.nextFloat01() * 2.0f - 1.0f;
        low += kHigh * (noise - low);
        const float bright = noise - low; // high-passed
        float s = 0.0f;
        switch (d) {
        case Kick:
            phase += (48.0f + 120.0f * std::exp(-t / 0.03f)) / rate;
            s = std::sin(kTwoPi * phase) * std::exp(-t / 0.16f) + 0.3f * noise * std::exp(-t / 0.003f);
            break;
        case Snare:
            phase += 190.0f / rate;
            s = 0.6f * std::sin(kTwoPi * phase) * std::exp(-t / 0.06f) + 0.9f * bright * std::exp(-t / 0.11f);
            break;
        case Hat:
            s = bright * std::exp(-t / 0.025f);
            break;
        case OpenHat:
            s = bright * std::exp(-t / 0.16f);
            break;
        case Crash:
            s = bright * std::min(1.0f, t / 0.002f) * std::exp(-t / 0.6f);
            break;
        case kDrums:
            break;
        }
        const float tail = static_cast<float>(out.size() - 1 - i) / (0.005f * rate); // a 5 ms fade: no click
        out[i] = s * std::min(1.0f, tail);
    }
    return out;
}

// ---- Scores ----

struct Part {
    Patch patch;
    float gain, pan, echo; // echo: how much goes to the ping-pong echo
    int steps;             // per bar
    std::vector<std::string_view> patterns;
    std::string_view form;
};

struct Score {
    int bpm, bars;
    float echoFeedback, echoLevel; // the echo repeats every 3 sixteenths (a dotted eighth)
    std::vector<Part> parts;
};

// One step's sound: up to 4 notes (MIDI numbers), or drum hits (a mask of Drum bits), lasting `length` steps.
struct Event {
    int step = 0, length = 1;
    std::array<int, 4> notes{};
    int count = 0;
    unsigned drums = 0;
};

// A note with its octave ("C4", "F#3", "Bb2"), or a chord: a root and a quality, no octave ("Dm", "FM7", "Bb").
bool parseNote(std::string_view tok, Event& e)
{
    constexpr std::string_view kLetters = "C D EF G A B"; // the index is the semitones above C
    const size_t letter = tok.empty() || tok[0] == ' ' ? std::string_view::npos : kLetters.find(tok[0]);
    if (letter == std::string_view::npos) {
        return false;
    }
    int pitch = static_cast<int>(letter);
    tok.remove_prefix(1);
    if (!tok.empty() && (tok[0] == '#' || tok[0] == 'b')) {
        pitch += tok[0] == '#' ? 1 : -1;
        tok.remove_prefix(1);
    }
    if (!tok.empty() && tok[0] >= '0' && tok[0] <= '9') {
        if (tok.size() != 1) {
            return false;
        }
        e.notes[0] = 12 * (tok[0] - '0' + 1) + pitch; // MIDI: C4 is 60
        e.count = 1;
        return true;
    }
    struct Quality {
        std::string_view name;
        std::array<int, 4> intervals;
        int count;
    };
    constexpr std::array<Quality, 7> kQualities{{{"", {0, 4, 7}, 3},
                                                 {"m", {0, 3, 7}, 3},
                                                 {"7", {0, 4, 7, 10}, 4},
                                                 {"m7", {0, 3, 7, 10}, 4},
                                                 {"M7", {0, 4, 7, 11}, 4},
                                                 {"s4", {0, 5, 7}, 3},
                                                 {"s2", {0, 2, 7}, 3}}};
    for (const Quality& q : kQualities) {
        if (q.name == tok) {
            for (int i = 0; i < q.count; ++i) {
                e.notes[static_cast<size_t>(i)] =
                    kPadLowest + ((pitch + q.intervals[static_cast<size_t>(i)] - kPadLowest) % 12 + 12) % 12;
            }
            e.count = q.count;
            return true;
        }
    }
    return false;
}

// The part's events across the whole loop; false if a token is malformed or the part is not `bars` long.
bool expand(const Part& part, int bars, std::vector<Event>& events)
{
    int step = 0;
    for (const char letter : part.form) {
        if (letter == ' ') {
            continue;
        }
        if (letter == '.') {
            step += part.steps;
            continue;
        }
        const auto index = static_cast<size_t>(letter - 'A');
        if (letter < 'A' || index >= part.patterns.size()) {
            return false;
        }
        std::string_view text = part.patterns[index];
        while (!text.empty()) {
            const size_t start = text.find_first_not_of(' ');
            if (start == std::string_view::npos) {
                break;
            }
            text.remove_prefix(start);
            const std::string_view tok = text.substr(0, text.find(' '));
            text.remove_prefix(tok.size());
            if (tok == "|") {
                continue;
            }
            if (tok == "-") {
                if (!events.empty() && events.back().step + events.back().length == step) {
                    ++events.back().length;
                }
            } else if (tok != ".") {
                Event e;
                e.step = step;
                if (part.patch.wave == Waveform::Drums) {
                    for (const char c : tok) {
                        const size_t d = std::string_view("kshoc").find(c);
                        if (d == std::string_view::npos) {
                            return false;
                        }
                        e.drums |= 1u << d;
                    }
                } else if (!parseNote(tok, e)) {
                    return false;
                }
                events.push_back(e);
            }
            ++step;
        }
    }
    return step == bars * part.steps;
}

// The loop being mixed: its two channels and what goes to the echo.
struct Mix {
    std::vector<float> left, right, send;
};

// Adds `note` x gain into the mix from frame `start`, at `pan` (0 left, 1 right; constant power) and with `echo` of it
// sent to the echo, wrapping round the loop's end.
void addLooped(Mix& mix, const std::vector<float>& note, size_t start, float gain, float pan, float echo)
{
    const float toLeft = gain * std::cos(pan * kTwoPi / 4.0f), toRight = gain * std::sin(pan * kTwoPi / 4.0f);
    const float toSend = gain * echo;
    const size_t n = mix.left.size();
    size_t j = start % n;
    for (size_t i = 0; i < note.size();) {
        const size_t run = std::min(note.size() - i, n - j);
        float* const left = mix.left.data() + j;
        float* const right = mix.right.data() + j;
        float* const send = mix.send.data() + j;
        const float* const from = note.data() + i;
        for (size_t k = 0; k < run; ++k) {
            left[k] += from[k] * toLeft;
            right[k] += from[k] * toRight;
        }
        if (toSend != 0.0f) { // most parts send nothing: skip the third buffer's memory traffic
            for (size_t k = 0; k < run; ++k) {
                send[k] += from[k] * toSend;
            }
        }
        i += run;
        j = 0;
    }
}

// Adds a ping-pong echo of the send to the mix, and returns the mix's peak. The first repeat comes `delay` frames
// later on the left, the next as long again on the right, and so on, each `feedback` times the last, at `level`:
// left[i] = send[i - d] + feedback^2 left[i - 2d] and right[i] = feedback left[i - d], so a ring of 2d frames is all
// the memory it needs. It starts 8 repeats before the loop's end and runs on round, so the repeats that cross the end
// land at the start (what an 8th repeat leaves out is under 0.01%).
float addEcho(Mix& mix, size_t delay, float feedback, float level)
{
    const size_t n = mix.send.size();
    delay = std::clamp<size_t>(delay, 1, n);
    const size_t warm = std::min(n, 8 * delay);
    std::vector<float> ring(2 * delay); // the left repeats of the last 2d frames, oldest first at `at`
    size_t at = 0;
    float peak = 1e-6f;
    for (size_t k = 0; k < warm + n; ++k) {
        const size_t i = k < warm ? n - warm + k : k - warm;
        const float twoBack = ring[at], oneBack = ring[at < delay ? at + delay : at - delay];
        const float left = mix.send[i >= delay ? i - delay : i + n - delay] + feedback * feedback * twoBack;
        ring[at] = left;
        at = at + 1 == ring.size() ? 0 : at + 1;
        if (k >= warm) {
            mix.left[i] += level * left;
            mix.right[i] += level * feedback * oneBack;
            peak = std::max(peak, std::max(std::fabs(mix.left[i]), std::fabs(mix.right[i])));
        }
    }
    return peak;
}

MusicBuffer render(const Score& score, int sampleRate)
{
    const auto rate = static_cast<float>(sampleRate);
    const double framesPerBar = 4.0 * 60.0 * sampleRate / score.bpm;
    const auto frames = static_cast<size_t>(std::llround(score.bars * framesPerBar));
    Mix mix{std::vector<float>(frames), std::vector<float>(frames), std::vector<float>(frames)};
    for (const Part& part : score.parts) {
        std::vector<Event> events;
        if (!expand(part, score.bars, events)) {
            return {};
        }
        const double framesPerStep = framesPerBar / part.steps;
        // A note is rendered once and reused wherever it recurs with the same length, and a chord is the sum of its
        // notes, made once; a drum hit, once.
        std::map<std::pair<int, size_t>, std::vector<float>> notes;
        std::map<std::tuple<std::array<int, 4>, int, size_t>, std::vector<float>> sounds;
        std::array<std::vector<float>, kDrums> hits;
        for (const Event& e : events) {
            const auto start = static_cast<size_t>(std::llround(e.step * framesPerStep));
            if (part.patch.wave == Waveform::Drums) {
                for (size_t d = 0; d < kDrums; ++d) {
                    if ((e.drums & (1u << d)) != 0) {
                        if (hits[d].empty()) {
                            hits[d] = renderDrum(static_cast<Drum>(d), rate);
                        }
                        const bool offbeat = (d == Hat || d == OpenHat) && e.step % 2 == 1;
                        addLooped(mix, hits[d], start, part.gain * kDrumGain[d] * (offbeat ? 0.6f : 1.0f), kDrumPan[d],
                                  0.0f);
                    }
                }
                continue;
            }
            const auto hold = static_cast<size_t>(std::llround(e.length * framesPerStep));
            const auto noteOf = [&](int midi) -> const std::vector<float>& {
                auto [it, fresh] = notes.try_emplace({midi, hold});
                if (fresh) {
                    const float hz = 440.0f * std::exp2(static_cast<float>(midi - 69) / 12.0f);
                    it->second = renderSoftNote(part.patch, hz, hold, rate);
                }
                return it->second;
            };
            if (e.count == 1) {
                addLooped(mix, noteOf(e.notes[0]), start, part.gain, part.pan, part.echo);
                continue;
            }
            auto [chord, fresh] = sounds.try_emplace({e.notes, e.count, hold});
            for (int v = 0; fresh && v < e.count; ++v) {
                const std::vector<float>& note = noteOf(e.notes[static_cast<size_t>(v)]);
                chord->second.resize(note.size());
                for (size_t i = 0; i < note.size(); ++i) {
                    chord->second[i] += note[i];
                }
            }
            addLooped(mix, chord->second, start, part.gain, part.pan, part.echo);
        }
    }
    const float peak =
        addEcho(mix, static_cast<size_t>(std::llround(3.0 * framesPerBar / 16.0)), score.echoFeedback, score.echoLevel);
    const float scale = kPeak * 32767.0f / peak;
    const auto pcm = [scale](float x) { // rounds half away from zero, as std::lround does, without its call
        const float y = x * scale;
        return static_cast<int16_t>(y + (y < 0.0f ? -0.5f : 0.5f));
    };
    MusicBuffer out;
    out.bpm = score.bpm;
    out.bars = score.bars;
    out.stereo.resize(2 * frames);
    for (size_t i = 0; i < frames; ++i) {
        out.stereo[2 * i] = pcm(mix.left[i]);
        out.stereo[2 * i + 1] = pcm(mix.right[i]);
    }
    return out;
}

// ---- The tracks ----

// Menu: F major, 96 bpm, 16 bars, A B. A (bars 1-8): a square lead rises over Fmaj7-Am7-Bbmaj7-C and settles from a
// suspended C onto C. B (9-16): a calmer answer over Dm7-Am7-Bbmaj7-F that climbs back through Gm7 to C for the loop.
// The drums rest for B's first two bars.
Score menuScore()
{
    return {
        .bpm = 96,
        .bars = 16,
        .echoFeedback = 0.35f,
        .echoLevel = 0.4f,
        .parts = {
            {.patch = kSquareLead,
             .gain = 0.32f,
             .pan = 0.45f,
             .echo = 0.35f,
             .steps = 8,
             .patterns = {". C5 A4 C5 E5 - D5 C5 | E5 - - - . C5 D5 E5 | F5 - D5 - Bb4 - C5 D5 | E5 - D5 C5 G4 - - - | "
                          ". C5 A4 C5 E5 - G5 F5 | E5 - - C5 D5 - E5 G5 | A5 - F5 D5 . G5 - F5 | F5 - - - E5 - - -",
                          "F5 - - - E5 - D5 - | C5 - - - - - . . | D5 - F5 - A5 - G5 F5 | F5 - - - . A4 C5 F5 | "
                          "A5 - G5 - F5 - E5 F5 | E5 - C5 - A4 - - G4 | Bb4 - D5 - F5 - G5 A5 | Bb5 - - - G5 - E5 -"},
             .form = "AB"},
            {.patch = kPad,
             .gain = 0.16f,
             .pan = 0.5f,
             .echo = 0.1f,
             .steps = 2,
             .patterns = {"FM7 - Am7 - BbM7 - C - FM7 - Am7 - BbM7 Gm7 Cs4 C",
                          "Dm7 - Am7 - BbM7 - F - Dm7 - Am7 - Gm7 - Cs4 C"},
             .form = "AB"},
            {.patch = kBass,
             .gain = 0.5f,
             .pan = 0.5f,
             .echo = 0.0f,
             .steps = 8,
             .patterns = {"F2 - - - C3 - F2 -", "A2 - - - E2 - A2 -", "Bb2 - - - F2 - Bb2 -", "C3 - - - G2 - C3 -",
                          "Bb2 - - - G2 - D3 -", "C3 - - - G2 - E2 -", "D3 - - - A2 - D3 -", "G2 - - - D3 - G2 -"},
             .form = "ABCDABEF GBCAGBHF"},
            {.patch = kDrumKit,
             .gain = 0.55f,
             .pan = 0.5f,
             .echo = 0.0f,
             .steps = 16,
             .patterns = {"kh . h . sh . h k h . kh . sh . h .", "kh . h . sh . h k h . kh . s . s s",
                          "ckh . h . sh . h k h . kh . sh . h .", "kh . h . sh . h k h . kh . sh . o ."},
             .form = "CAADAAAB ..CDAAAB"}}};
}

// Arena 1 (Proving Grounds; Lava Isle's too before v1.1): D minor with a bright A major for its dominant, 144 bpm, 24
// bars, A A' B. A: a saw-lead riff over Dm-Bb-C-A. A': the riff again, an arpeggio joining, and a higher ending. B:
// Gm-Bb-F-C with long notes over a four-on-the-floor beat, climbing to a high D before A major turns the loop round.
Score arena1Score()
{
    return {
        .bpm = 144,
        .bars = 24,
        .echoFeedback = 0.3f,
        .echoLevel = 0.3f,
        .parts = {{.patch = kSawLead,
                   .gain = 0.3f,
                   .pan = 0.5f,
                   .echo = 0.25f,
                   .steps = 16,
                   .patterns = {"D5 - - D5 - - F5 - E5 - D5 - C5 - A4 - | D5 - - - - - . . A4 - C5 - D5 - F5 - | "
                                "F5 - - D5 - - Bb4 - D5 - - - - - . . | E5 - - C5 - - G4 - C5 - E5 - G5 - - -",
                                "D5 - - D5 - - F5 - E5 - D5 - C5 - A4 - | D5 - - - - - . . F5 - E5 - D5 - E5 - | "
                                "F5 - - - D5 - - - G5 - - - E5 - - - | C#5 - - - E5 - - - A5 - - - E5 - C#5 -",
                                "A5 - - A5 - - G5 - F5 - E5 - D5 - E5 - | F5 - - - - - . . D5 - E5 - F5 - A5 - | "
                                "Bb5 - - - A5 - F5 - G5 - - - - - E5 - | E5 - - - C#5 - - - A4 - C#5 - E5 - - -",
                                "D5 - - - - - - - G5 - - - Bb5 - - - | A5 - - - - - - - F5 - - - D5 - - - | "
                                "C5 - - - F5 - - - A5 - - - G5 - - - | G5 - - - - - - - E5 - - - - - . .",
                                "D5 - - - - - - - G5 - - - A5 - Bb5 - | D6 - - - - - - - Bb5 - - - A5 - F5 - | "
                                "G5 - - - E5 - - - C5 - - - E5 - G5 - | A5 - - - - - - - E5 - - - C#5 - - -"},
                   .form = "ABACDE"},
                  {.patch = kPluck,
                   .gain = 0.18f,
                   .pan = 0.35f,
                   .echo = 0.2f,
                   .steps = 16,
                   .patterns = {"D4 F4 A4 F4 D4 F4 A4 F4 D4 F4 A4 F4 D4 F4 A4 F4",
                                "Bb3 D4 F4 D4 Bb3 D4 F4 D4 Bb3 D4 F4 D4 Bb3 D4 F4 D4",
                                "C4 E4 G4 E4 C4 E4 G4 E4 C4 E4 G4 E4 C4 E4 G4 E4",
                                "Bb3 D4 F4 D4 Bb3 D4 F4 D4 C4 E4 G4 E4 C4 E4 G4 E4",
                                "A3 C#4 E4 C#4 A3 C#4 E4 C#4 A3 C#4 E4 C#4 A3 C#4 E4 C#4",
                                "G3 Bb3 D4 Bb3 G3 Bb3 D4 Bb3 G3 Bb3 D4 Bb3 G3 Bb3 D4 Bb3",
                                "F3 A3 C4 A3 F3 A3 C4 A3 F3 A3 C4 A3 F3 A3 C4 A3"},
                   .form = "........ AABCAADE FBGCFBCE"},
                  {.patch = kPad,
                   .gain = 0.12f,
                   .pan = 0.5f,
                   .echo = 0.0f,
                   .steps = 2,
                   .patterns = {"Dm - Dm - Bb - C - Dm - Dm - Bb C A -", "Gm - Bb - F - C - Gm - Bb - C - A -"},
                   .form = "AAB"},
                  {.patch = kBass,
                   .gain = 0.55f,
                   .pan = 0.5f,
                   .echo = 0.0f,
                   .steps = 8,
                   .patterns = {"D2 D2 D3 D2 D2 D2 D3 C3", "D2 D2 D3 D2 A2 A2 C3 A2", "Bb1 Bb1 Bb2 Bb1 Bb1 Bb1 Bb2 F2",
                                "C2 C2 C3 C2 C2 C2 C3 G2", "Bb1 Bb1 Bb2 Bb1 C2 C2 C3 C2", "A1 A1 A2 A1 A1 E2 A2 C#3",
                                "G1 G1 G2 G1 G1 G1 G2 D2", "F2 F2 F3 F2 F2 F2 F3 C3"},
                   .form = "ABCDABEF ABCDABEF GCHDGCDF"},
                  {.patch = kDrumKit,
                   .gain = 0.7f,
                   .pan = 0.5f,
                   .echo = 0.0f,
                   .steps = 16,
                   .patterns = {"kh h h h sh h kh h kh h kh h sh h h k", "kh h h h sh h kh h s h s s s s s s",
                                "ckh h h h sh h kh h kh h kh h sh h h k", "k h o h ks h o h k h o h ks h o h",
                                "ck h o h ks h o h k h o h ks h o h"},
                   .form = "CAAAAAAB CAAAAAAB EDDDDDDB"}}};
}

// Arena 2 (Sky Docks): G major lifted by C# (the A major chord), 132 bpm, 24 bars, A B A'. A: wide leaps in a square
// lead over G-A-Em7-D, a sparkling arpeggio all through, and a three-three-two bass. B: Cmaj7-D-Bm7-Em7, climbing to
// a high D. A': A again, falling back down from that D.
Score arena2Score()
{
    return {132,
            24,
            0.4f,
            0.35f,
            {{.patch = kSquareLead,
              .gain = 0.28f,
              .pan = 0.55f,
              .echo = 0.4f,
              .steps = 8,
              .patterns = {"D5 - - G5 - - A5 - | B5 - - - - - C#6 - | B5 - - - G5 - E5 - | F#5 - - - - - . .",
                           "D5 - - G5 - - A5 - | C#6 - - - B5 - A5 - | G5 - - E5 - - D5 - | D5 - - - - - . .",
                           "E5 - - - G5 - - - | F#5 - - - A5 - - - | B5 - - - A5 - F#5 - | G5 - - - - - . .",
                           "E5 - - - G5 - B5 - | A5 - - - F#5 - D5 - | G5 - - - B5 - E6 - | D6 - - - - - . .",
                           "D6 - - B5 - - G5 - | A5 - - - C#6 - B5 - | G5 - - - E5 - G5 - | A5 - - - - - F#5 -"},
              .form = "ABCDAE"},
             {.patch = kPluck,
              .gain = 0.15f,
              .pan = 0.4f,
              .echo = 0.3f,
              .steps = 16,
              .patterns = {"G3 D4 A4 B4 G3 D4 A4 B4 G3 D4 A4 B4 G3 D4 A4 B4",
                           "A3 E4 B4 C#5 A3 E4 B4 C#5 A3 E4 B4 C#5 A3 E4 B4 C#5",
                           "E3 B3 F#4 G4 E3 B3 F#4 G4 E3 B3 F#4 G4 E3 B3 F#4 G4",
                           "D3 A3 E4 F#4 D3 A3 E4 F#4 D3 A3 E4 F#4 D3 A3 E4 F#4",
                           "C4 G4 B4 E5 C4 G4 B4 E5 C4 G4 B4 E5 C4 G4 B4 E5",
                           "B3 F#4 A4 D5 B3 F#4 A4 D5 B3 F#4 A4 D5 B3 F#4 A4 D5",
                           "D3 A3 E4 G4 D3 A3 E4 G4 D3 A3 E4 F#4 D3 A3 E4 F#4"},
              .form = "ABCDABED EDFCEDCG ABCDABED"},
             {.patch = kPad,
              .gain = 0.13f,
              .pan = 0.5f,
              .echo = 0.15f,
              .steps = 2,
              .patterns = {"G - A - Em7 - D - G - A - CM7 - D -", "CM7 - D - Bm7 - Em7 - CM7 - D - Em7 - Ds4 D"},
              .form = "ABA"},
             {.patch = kBass,
              .gain = 0.5f,
              .pan = 0.5f,
              .echo = 0.0f,
              .steps = 8,
              .patterns = {"G2 - - G2 - - D3 -", "A2 - - A2 - - E3 -", "E2 - - E2 - - B2 -", "D2 - - D2 - - A2 -",
                           "C3 - - C3 - - G2 -", "B1 - - B1 - - F#2 -", "D2 - - D2 - - F#2 A2"},
              .form = "ABCDABEG EDFCEDCG ABCDABEG"},
             {.patch = kDrumKit,
              .gain = 0.6f,
              .pan = 0.5f,
              .echo = 0.0f,
              .steps = 16,
              .patterns = {"kh . h . sh . h . h . kh . sh . o .", "kh . h k sh . h . kh . s . s s s s",
                           "ckh . h . sh . h . h . kh . sh . o .", "kh h h h sh h h h h h kh h sh h o h",
                           "ckh h h h sh h h h h h kh h sh h o h"},
              .form = "CAAAAAAB EDDDDDDB CAAAAAAB"}}};
}

// Arena 3 (Lava Isle, v1.1 P0-2): E minor, darkened by a Phrygian F and turned round by B major, 152 bpm, 24 bars,
// A B A'. A: a clipped saw riff over Em-F-Em, then a climb over C-D to B. B: Am-C-G-D and Am-C-Bsus4-B in long notes,
// up to a high D#. A': the riff, and a higher climb that falls back to B for the loop. A syncopated bass, an arpeggio
// from B on, and a beat whose kick pushes ahead of the snare.
Score arena3Score()
{
    return {
        .bpm = 152,
        .bars = 24,
        .echoFeedback = 0.3f,
        .echoLevel = 0.3f,
        .parts = {{.patch = kSawLead,
                   .gain = 0.3f,
                   .pan = 0.5f,
                   .echo = 0.25f,
                   .steps = 16,
                   .patterns = {"E5 - . E5 . G5 - . F#5 - E5 - B4 - . . | E5 - . E5 . G5 - . A5 - G5 - F#5 - E5 - | "
                                "F5 - . F5 . A5 - . G5 - F5 - E5 - . . | E5 - - - - - - - . . B4 - D5 - E5 -",
                                "G5 - - E5 - - C5 - E5 - G5 - C6 - B5 - | A5 - - F#5 - - D5 - F#5 - A5 - D6 - C6 - | "
                                "B5 - - - D#5 - - - F#5 - - - B5 - - - | A5 - G5 - F#5 - D#5 - B4 - - - . . . .",
                                "C6 - - - - - - - B5 - - - A5 - - - | G5 - - - - - - - E5 - - - G5 - - - | "
                                "B5 - - - - - - - D6 - - - B5 - - - | A5 - - - - - - - F#5 - - - D5 - - -",
                                "C6 - - - - - - - E6 - - - C6 - - - | G5 - - - - - - - E5 - - - G5 - - - | "
                                "E5 - - - - - - - F#5 - - - A5 - - - | B5 - - - - - - - D#6 - - - - - . .",
                                "G5 - - E5 - - C5 - E5 - G5 - C6 - E6 - | D6 - - A5 - - F#5 - A5 - D6 - F#6 - E6 - | "
                                "D#6 - - - B5 - - - F#5 - - - D#5 - - - | F#5 - - - - - - - D#5 - - - B4 - - -"},
                   .form = "ABCDAE"},
                  {.patch = kPluck,
                   .gain = 0.17f,
                   .pan = 0.62f,
                   .echo = 0.2f,
                   .steps = 16,
                   .patterns = {"E3 B3 E4 G4 B4 G4 E4 B3 E3 B3 E4 G4 B4 G4 E4 B3",
                                "F3 C4 F4 A4 C5 A4 F4 C4 F3 C4 F4 A4 C5 A4 F4 C4",
                                "C3 G3 C4 E4 G4 E4 C4 G3 C3 G3 C4 E4 G4 E4 C4 G3",
                                "D3 A3 D4 F#4 A4 F#4 D4 A3 D3 A3 D4 F#4 A4 F#4 D4 A3",
                                "B2 F#3 B3 D#4 F#4 D#4 B3 F#3 B2 F#3 B3 D#4 F#4 D#4 B3 F#3",
                                "A2 E3 A3 C4 E4 C4 A3 E3 A2 E3 A3 C4 E4 C4 A3 E3",
                                "G2 D3 G3 B3 D4 B3 G3 D3 G2 D3 G3 B3 D4 B3 G3 D3"},
                   .form = "........ FCGDFCEE AABACDEE"},
                  {.patch = kPad,
                   .gain = 0.12f,
                   .pan = 0.5f,
                   .echo = 0.1f,
                   .steps = 2,
                   .patterns = {"Em - Em - F - Em - C - D - B - B -", "Am - C - G - D - Am - C - Bs4 - B -"},
                   .form = "ABA"},
                  {.patch = kBass,
                   .gain = 0.55f,
                   .pan = 0.5f,
                   .echo = 0.0f,
                   .steps = 8,
                   .patterns = {"E2 - E3 E2 - E2 D3 E2", "F2 - F3 F2 - F2 E3 F2", "C2 - C3 C2 - C2 G2 C2",
                                "D2 - D3 D2 - D2 A2 D2", "B1 - B2 B1 - B1 F#2 B1", "B1 - B2 B1 D#2 - F#2 A2",
                                "A1 - A2 A1 - A1 E2 A1", "G1 - G2 G1 - G1 D2 G1"},
                   .form = "AABACDEF GCHDGCEF AABACDEF"},
                  {.patch = kDrumKit,
                   .gain = 0.7f,
                   .pan = 0.5f,
                   .echo = 0.0f,
                   .steps = 16,
                   .patterns = {"kh . h k sh . h . kh . h k sh . h h", "kh . h k sh . h . s . s s ks s s s",
                                "ckh . h k sh . h . kh . h k sh . h h", "k . o . ks . o . k k o . ks . o o",
                                "ck . o . ks . o . k k o . ks . o o"},
                   .form = "CAAAAAAB EDDDDDDB CAAAAAAB"}}};
}

// The final minute (v1.1 P0-3), on every arena: C minor, 168 bpm, faster than any arena's, 16 bars, A B. A: a
// repeated-note saw lead over Cm-Ab-Bb and Cm-Ab-G, sixteenth arpeggios and an octave bass under it, four on the floor
// with sixteenth hats. B: Fm-Ab-Bb-Cm in long notes, then a run up through Fm, Ab and G that hands back to C.
Score finalMinuteScore()
{
    return {
        .bpm = 168,
        .bars = 16,
        .echoFeedback = 0.25f,
        .echoLevel = 0.25f,
        .parts = {
            {.patch = kSawLead,
             .gain = 0.28f,
             .pan = 0.5f,
             .echo = 0.2f,
             .steps = 16,
             .patterns = {"C5 . C5 . Eb5 . C5 . G5 - - - F5 - Eb5 - | D5 . D5 . Eb5 . F5 . G5 - - - . . . . | "
                          "Ab5 . Ab5 . G5 . F5 . Eb5 - - - C5 - Eb5 - | F5 . F5 . G5 . F5 . D5 - - - Bb4 - - -",
                          "C5 . C5 . Eb5 . C5 . G5 - - - Bb5 - G5 - | C6 - - - Bb5 - G5 - Eb5 - - - . . . . | "
                          "Ab5 . Ab5 . C6 . Ab5 . Eb5 - - - F5 - G5 - | B5 - - - - - - - D6 - - - B5 - G5 -",
                          "F5 - - - Ab5 - - - C6 - - - Ab5 - - - | Eb5 - - - Ab5 - - - C6 - - - Eb6 - - - | "
                          "D6 - - - Bb5 - - - F5 - - - D6 - - - | C6 - - - G5 - - - Eb5 - - - G5 - - -",
                          "F5 - Ab5 - C6 - F6 - Eb6 - C6 - Ab5 - F5 - | Ab5 - C6 - Eb6 - C6 - Ab5 - Eb5 - C5 - Eb5 - | "
                          "G5 - B5 - D6 - F6 - D6 - B5 - G5 - D5 - | B4 - - - D5 - - - F5 - - - G5 - - -"},
             .form = "ABCD"},
            {.patch = kPluck,
             .gain = 0.16f,
             .pan = 0.38f,
             .echo = 0.2f,
             .steps = 16,
             .patterns = {"C4 Eb4 G4 C5 G4 Eb4 C4 Eb4 G4 C5 G4 Eb4 C4 Eb4 G4 Eb4",
                          "C4 Eb4 Ab4 C5 Ab4 Eb4 C4 Eb4 Ab4 C5 Ab4 Eb4 C4 Eb4 Ab4 Eb4",
                          "D4 F4 Bb4 D5 Bb4 F4 D4 F4 Bb4 D5 Bb4 F4 D4 F4 Bb4 F4",
                          "D4 G4 B4 D5 B4 G4 D4 G4 B4 D5 B4 G4 D4 G4 B4 G4",
                          "C4 F4 Ab4 C5 Ab4 F4 C4 F4 Ab4 C5 Ab4 F4 C4 F4 Ab4 F4"},
             .form = "AABCAABD EBCAEBDD"},
            {.patch = kPad,
             .gain = 0.12f,
             .pan = 0.5f,
             .echo = 0.0f,
             .steps = 2,
             .patterns = {"Cm - Cm - Ab - Bb - Cm - Cm - Ab - G -", "Fm - Ab - Bb - Cm - Fm - Ab - G - G -"},
             .form = "AB"},
            {.patch = kBass,
             .gain = 0.55f,
             .pan = 0.5f,
             .echo = 0.0f,
             .steps = 8,
             .patterns = {"C2 C3 C2 C3 C2 C3 Bb2 G2", "Ab1 Ab2 Ab1 Ab2 Ab1 Ab2 Eb2 Ab1",
                          "Bb1 Bb2 Bb1 Bb2 Bb1 Bb2 F2 Bb1", "G1 G2 G1 G2 G1 G2 B1 D2", "F1 F2 F1 F2 F1 F2 C2 F1"},
             .form = "AABCAABD EBCAEBDD"},
            {.patch = kDrumKit,
             .gain = 0.7f,
             .pan = 0.5f,
             .echo = 0.0f,
             .steps = 16,
             .patterns = {"kh h h h ksh h h h kh h h h ksh h h h", "kh h h h ksh h h h s s s s ks s s s",
                          "ckh h h h ksh h h h kh h h h ksh h h h", "kh h o h ksh h o h kh h o h ksh h o h"},
             .form = "CAAAAAAB CDDDDDDB"}}};
}

} // namespace

MusicBuffer composeTrack(MusicTrack t, int sampleRate)
{
    if (sampleRate <= 0) {
        return {};
    }
    switch (t) {
    case MusicTrack::Menu:
        return render(menuScore(), sampleRate);
    case MusicTrack::Arena1:
        return render(arena1Score(), sampleRate);
    case MusicTrack::Arena2:
        return render(arena2Score(), sampleRate);
    case MusicTrack::Arena3:
        return render(arena3Score(), sampleRate);
    case MusicTrack::FinalMinute:
        return render(finalMinuteScore(), sampleRate);
    case MusicTrack::Count:
        break;
    }
    return {};
}

MusicTrack arenaTrack(sim::ArenaId arena)
{
    if (arena == sim::ArenaId::SkyDocks) {
        return MusicTrack::Arena2;
    }
    return arena == sim::ArenaId::LavaIsle ? MusicTrack::Arena3 : MusicTrack::Arena1;
}

} // namespace kr::game
