// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// ADR-001's own mixer (M6 D18), heard only as sample buffers: the tests drive Mixer directly and never open an audio
// device or a stream (rule P9).
#include "game/audio/Mixer.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <doctest/doctest.h>
#include <numbers>
#include <optional>
#include <thread>
#include <vector>

using kr::game::EngineVoice;
using kr::game::kCommandCapacity;
using kr::game::kMixRate;
using kr::game::kOneShotVoices;
using kr::game::MixBus;
using kr::game::Mixer;
using kr::game::MusicBuffer;
using kr::game::MusicTrack;
using kr::game::SfxId;

namespace {

constexpr MixBus kUnity{1.0f, 1.0f, 1.0f};
constexpr float kTiny = 1e-5f;
constexpr int kFadeFrames = kMixRate / 2; // the music's 0.5 s crossfade

std::vector<int16_t> constant(int16_t value, size_t samples)
{
    return std::vector<int16_t>(samples, value);
}

// A stereo music loop of `frames` frames, the same on both channels.
MusicBuffer stereoOf(const std::vector<int16_t>& mono)
{
    MusicBuffer m;
    for (const int16_t s : mono) {
        m.stereo.push_back(s);
        m.stereo.push_back(s);
    }
    return m;
}

// Renders `frames` frames into a buffer that starts out as garbage, so a sample the mixer never wrote shows.
std::vector<float> render(Mixer& m, int frames)
{
    std::vector<float> out(2 * static_cast<size_t>(frames), 7.0f);
    m.render(out.data(), frames);
    return out;
}

float left(const std::vector<float>& s, size_t frame)
{
    return s[2 * frame];
}

float right(const std::vector<float>& s, size_t frame)
{
    return s[2 * frame + 1];
}

float largestStep(const std::vector<float>& s, size_t fromFrame)
{
    float step = 0.0f;
    for (size_t f = fromFrame + 1; 2 * f < s.size(); ++f) {
        step = std::max(step, std::abs(left(s, f) - left(s, f - 1)));
    }
    return step;
}

// The left channel's zero crossings in one second of `seat 0`'s engine at `rate`.
int engineCrossings(float rate)
{
    std::vector<int16_t> loop;
    for (int i = 0; i < 10 * 441; ++i) { // 10 cycles at 100 Hz, offset by half a sample so no sample is exactly 0
        loop.push_back(static_cast<int16_t>(12000.0 * std::sin(2.0 * std::numbers::pi * (i + 0.5) / 441.0)));
    }
    Mixer m;
    m.load({}, loop, {});
    m.setBus(kUnity);
    m.setEngine(0, EngineVoice{rate, 1.0f, 0.5f});
    (void)render(m, 1024); // the ramp to the new rate and gain
    const std::vector<float> s = render(m, kMixRate);
    int crossings = 0;
    for (size_t f = 1; 2 * f < s.size(); ++f) {
        crossings += (left(s, f - 1) < 0.0f) != (left(s, f) < 0.0f) ? 1 : 0;
    }
    return crossings;
}

} // namespace

TEST_SUITE("game/mixer") {
TEST_CASE("silence with nothing playing, before or after loading, and from an engine seat out of range")
{
    Mixer m;
    m.play(SfxId::RocketLaunch, 0.5f, 1.0f); // nothing loaded: nothing to play
    for (const float s : render(m, 256)) {
        CHECK(s == 0.0f);
    }
    m.load({constant(16384, 4410)}, constant(16384, 4410), {stereoOf(constant(16384, 100))});
    m.setEngine(8, EngineVoice{1.0f, 1.0f, 0.5f}); // there are 8 seats, 0 to 7
    m.play(SfxId::Explosion, 0.5f, 1.0f);          // an id with no samples
    for (const float s : render(m, 256)) {
        CHECK(s == 0.0f);
    }
}

TEST_CASE("a one-shot at pan 0 sounds only on the left, at pan 1 only on the right, and evenly at the centre")
{
    Mixer m;
    m.load({constant(16384, 4410)}, {}, {});
    m.setBus(kUnity);
    m.play(SfxId::RocketLaunch, 0.0f, 1.0f);
    std::vector<float> s = render(m, 64);
    CHECK(left(s, 10) == doctest::Approx(0.5f));
    CHECK(right(s, 10) == 0.0f);

    Mixer r;
    r.load({constant(16384, 4410)}, {}, {});
    r.setBus(kUnity);
    r.play(SfxId::RocketLaunch, 1.0f, 1.0f);
    s = render(r, 64);
    CHECK(left(s, 10) == 0.0f);
    CHECK(right(s, 10) == doctest::Approx(0.5f));

    Mixer c;
    c.load({constant(16384, 4410)}, {}, {});
    c.setBus(kUnity);
    c.play(SfxId::RocketLaunch, 0.5f, 1.0f);
    s = render(c, 64);
    CHECK(left(s, 10) == right(s, 10));
    CHECK(left(s, 10) == doctest::Approx(0.5f * 0.6875f)); // raylib's own centre level, so M3's effects keep theirs
}

TEST_CASE("a one-shot's gain and the effects buses scale it, and the music bus leaves it alone")
{
    Mixer m;
    m.load({constant(16384, 4410)}, {}, {});
    m.setBus(kUnity);
    m.play(SfxId::RocketLaunch, 0.0f, 0.5f);
    CHECK(left(render(m, 64), 10) == doctest::Approx(0.25f));
    m.setBus(MixBus{0.5f, 0.5f, 1.0f});
    CHECK(left(render(m, 64), 10) == doctest::Approx(0.0625f));
    m.setBus(MixBus{1.0f, 1.0f, 0.0f});
    CHECK(left(render(m, 64), 10) == doctest::Approx(0.25f));
}

TEST_CASE("the 25th one-shot steals the oldest voice")
{
    // Three effects at levels that tell them apart in the sum: the first play (the oldest) is the loud one.
    Mixer m;
    m.load({constant(2000, 4410), constant(100, 4410), constant(50, 4410)}, {}, {});
    m.setBus(kUnity);
    m.play(SfxId::RocketLaunch, 0.0f, 1.0f);
    for (int i = 1; i < kOneShotVoices; ++i) {
        m.play(SfxId::Explosion, 0.0f, 1.0f);
    }
    CHECK(left(render(m, 16), 8) * 32768.0f == doctest::Approx(2000.0f + 23.0f * 100.0f));
    m.play(SfxId::MineDrop, 0.0f, 1.0f);
    CHECK(left(render(m, 16), 8) * 32768.0f == doctest::Approx(23.0f * 100.0f + 50.0f));
}

TEST_CASE("an engine voice at rate 2 crosses zero twice as often as at rate 1")
{
    const int once = engineCrossings(1.0f);
    const int twice = engineCrossings(2.0f);
    CHECK(std::abs(once - 200) <= 2); // 100 Hz for one second
    CHECK(std::abs(twice - 2 * once) <= 2);
}

TEST_CASE("an engine's gain step is ramped over one buffer, with no jump above 0.05 between neighbours")
{
    Mixer m;
    m.load({}, constant(16384, 4410), {});
    m.setBus(kUnity);
    m.setEngine(0, EngineVoice{1.0f, 0.0f, 0.0f});
    CHECK(left(render(m, 512), 511) == 0.0f);
    m.setEngine(0, EngineVoice{1.0f, 1.0f, 0.0f});
    const std::vector<float> s = render(m, 512);
    CHECK(left(s, 0) <= 0.05f); // the previous buffer ended at 0
    CHECK(largestStep(s, 0) <= 0.05f);
    CHECK(left(s, 511) == doctest::Approx(0.5f));
}

TEST_CASE("music loops end to start without a discontinuity")
{
    // One cycle that starts on a steep slope away from 0, so a dropped, doubled or zeroed frame at the wrap shows.
    std::vector<int16_t> cycle;
    for (int i = 0; i < 100; ++i) {
        cycle.push_back(
            static_cast<int16_t>(16384.0 * std::sin(2.0 * std::numbers::pi * i / 100.0 + 0.25 * std::numbers::pi)));
    }
    float within = 0.0f;
    for (size_t i = 1; i < cycle.size(); ++i) {
        within = std::max(within, std::abs(static_cast<float>(cycle[i] - cycle[i - 1])) / 32768.0f);
    }
    Mixer m;
    m.load({}, {}, {stereoOf(cycle)});
    m.setBus(kUnity);
    m.setMusic(MusicTrack::Menu);
    const std::vector<float> s = render(m, kMixRate); // 0.5 s of fade-in, then the loop at full level
    CHECK(largestStep(s, kFadeFrames + 100) <= within + kTiny);
    const auto peak = *std::max_element(s.begin() + 2 * (kFadeFrames + 100), s.end());
    CHECK(peak >= 0.49f);
}

TEST_CASE("a music change crossfades over 0.5 s, and the two tracks' gains never sum above 1")
{
    Mixer m;
    m.load({}, {}, {stereoOf(constant(16384, 100)), stereoOf(constant(8192, 100))});
    m.setBus(kUnity);
    m.setMusic(MusicTrack::Menu);
    CHECK(left(render(m, kMixRate), kMixRate - 1) == doctest::Approx(0.5f));
    m.setMusic(MusicTrack::Menu); // the same track again changes nothing
    m.setMusic(MusicTrack::Arena1);
    const std::vector<float> s = render(m, kFadeFrames + 100);
    for (size_t f = 0; 2 * f < s.size(); ++f) {
        CHECK(left(s, f) <= 0.5f + kTiny); // a gain sum above 1 would rise above both tracks' level
        CHECK(left(s, f) >= 0.25f - kTiny);
    }
    CHECK(left(s, kFadeFrames / 2) == doctest::Approx(0.375f).epsilon(0.002));
    CHECK(left(s, kFadeFrames + 99) == doctest::Approx(0.25f));
    m.setMusic(std::nullopt);
    CHECK(std::abs(left(render(m, kFadeFrames + 100), kFadeFrames + 99)) <= kTiny);
}

TEST_CASE("the limiter keeps 30 full-scale voices within [-1, 1]")
{
    std::vector<int16_t> square;
    for (int i = 0; i < 4400; ++i) {
        square.push_back((i / 20) % 2 == 0 ? int16_t{32767} : int16_t{-32768});
    }
    Mixer m;
    m.load({square}, square, {});
    m.setBus(kUnity);
    for (int i = 0; i < kOneShotVoices; ++i) {
        m.play(SfxId::RocketLaunch, 0.0f, 1.0f);
    }
    for (uint8_t seat = 0; seat < 6; ++seat) {
        m.setEngine(seat, EngineVoice{1.0f, 1.0f, 0.0f});
    }
    const std::vector<float> s = render(m, 2048);
    for (const float x : s) {
        CHECK(x >= -1.0f);
        CHECK(x <= 1.0f);
    }
    CHECK(*std::max_element(s.begin(), s.end()) >= 0.99f); // limited, not muted
    CHECK(*std::min_element(s.begin(), s.end()) <= -0.99f);
}

TEST_CASE("300 posts before a render drop 44 and count them, and a render makes room again")
{
    Mixer m;
    for (int i = 0; i < 300; ++i) {
        m.setBus(kUnity);
    }
    CHECK(m.droppedCommands() == 300 - kCommandCapacity);
    (void)render(m, 16);
    m.setBus(kUnity);
    CHECK(m.droppedCommands() == 300 - kCommandCapacity);
}

TEST_CASE("review M2: a setMusic or setBus that a full queue dropped is kept, the latest of each, and retryPending() "
          "posts it once there is room")
{
    Mixer m;
    m.load({}, {}, {stereoOf(constant(16384, 100)), stereoOf(constant(8192, 100))});
    for (int i = 0; i < kCommandCapacity; ++i) { // a frame's flood of engine updates fills the queue
        m.setEngine(0, EngineVoice{});
    }
    m.setMusic(MusicTrack::Arena1);
    m.setMusic(MusicTrack::Menu); // the latest is the one kept
    m.setBus(MixBus{0.5f, 1.0f, 1.0f});
    CHECK(m.droppedCommands() == 3);
    m.retryPending(); // still full: both dropped again, and still kept
    CHECK(m.droppedCommands() == 5);
    CHECK(std::abs(left(render(m, 64), 63)) <= kTiny); // the render drains the engines' commands: no music yet
    m.retryPending();
    CHECK(m.droppedCommands() == 5);
    CHECK(left(render(m, kMixRate), kMixRate - 1) == doctest::Approx(0.25f)); // Menu, at master 0.5
    m.retryPending(); // nothing is pending now: the empty queue takes exactly kCommandCapacity more
    for (int i = 0; i < kCommandCapacity; ++i) {
        m.setEngine(0, EngineVoice{});
    }
    CHECK(m.droppedCommands() == 5);
}

TEST_CASE("commands apply in the order they were posted")
{
    Mixer m;
    m.load({constant(16384, 4410)}, {}, {});
    m.play(SfxId::RocketLaunch, 0.0f, 1.0f);
    m.setBus(MixBus{0.5f, 1.0f, 1.0f});
    m.setBus(MixBus{0.25f, 1.0f, 1.0f});
    CHECK(left(render(m, 16), 8) == doctest::Approx(0.125f));
    m.setBus(MixBus{0.25f, 1.0f, 1.0f});
    m.setBus(kUnity);
    CHECK(left(render(m, 16), 8) == doctest::Approx(0.5f));
}

TEST_CASE("one thread posts 100k commands while another renders: none is lost or reordered, and the queue stays whole")
{
    // The posts set the master bus to 1/N, 2/N ... N/N; the renderer hears the engine at master / 2, which must never
    // fall. The last post is retried until it lands, so the end is exactly N/N.
    constexpr int kPosts = 100000;
    Mixer m;
    m.load({}, constant(16384, 4410), {});
    m.setBus(MixBus{0.0f, 1.0f, 1.0f});
    m.setEngine(0, EngineVoice{1.0f, 1.0f, 0.0f});
    (void)render(m, 64); // the engine's ramp to full gain

    std::atomic<bool> posting{true};
    bool ordered = true;
    int renders = 0;
    std::thread audio([&] {
        std::vector<float> out(64);
        float heard = 0.0f;
        while (posting.load(std::memory_order_acquire)) {
            m.render(out.data(), 32);
            ordered = ordered && out[0] >= heard;
            heard = out[0];
            ++renders;
        }
    });
    for (int i = 1; i < kPosts; ++i) {
        m.setBus(MixBus{static_cast<float>(i) / kPosts, 1.0f, 1.0f});
    }
    for (uint32_t before = m.droppedCommands();; before = m.droppedCommands()) {
        m.setBus(kUnity);
        if (m.droppedCommands() == before) {
            break;
        }
        std::this_thread::yield();
    }
    posting.store(false, std::memory_order_release);
    audio.join();

    CHECK(ordered);
    CHECK(renders > 0);
    CHECK(left(render(m, 16), 8) == doctest::Approx(0.5f));
    // posted = applied + dropped: the queue is empty again, so exactly kCommandCapacity more fit and the next drops.
    const uint32_t dropped = m.droppedCommands();
    for (int i = 0; i < kCommandCapacity; ++i) {
        m.setBus(kUnity);
    }
    CHECK(m.droppedCommands() == dropped);
    m.setBus(kUnity);
    CHECK(m.droppedCommands() == dropped + 1);
}
} // TEST_SUITE("game/mixer")
