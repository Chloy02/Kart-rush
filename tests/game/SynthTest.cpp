// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The first sound effects (M3 D18), heard only as sample buffers: no test opens an audio device (rule P9). And the mix
// that places an effect around the camera.
#include "game/audio/Synth.hpp"

#include "game/audio/Sfx.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <doctest/doctest.h>
#include <limits>
#include <span>
#include <vector>

using kr::core::Vec3;
using kr::game::CameraView;
using kr::game::kSfxCount;
using kr::game::kSfxMilliseconds;
using kr::game::kSfxSampleRate;
using kr::game::mixFor;
using kr::game::SfxId;
using kr::game::synth;
using kr::game::synthEngineLoop;

namespace {

int peakOf(std::span<const int16_t> samples)
{
    int peak = 0;
    for (const int16_t s : samples) {
        peak = std::max(peak, std::abs(static_cast<int>(s)));
    }
    return peak;
}

std::vector<int16_t> sfx(SfxId id)
{
    return synth(id, kSfxSampleRate);
}

// The samples between `fromMs` and `toMs` (clamped to the buffer), at kSfxSampleRate.
std::span<const int16_t> ms(const std::vector<int16_t>& s, double fromMs, double toMs)
{
    const auto at = [&](double t) { return std::min(s.size(), static_cast<size_t>(t * kSfxSampleRate / 1000.0)); };
    return std::span<const int16_t>(s).subspan(at(fromMs), at(toMs) - at(fromMs));
}

// The samples between the fractions `from` and `to` of the buffer's length.
std::span<const int16_t> part(const std::vector<int16_t>& s, double from, double to)
{
    const auto at = [&](double f) { return static_cast<size_t>(f * static_cast<double>(s.size())); };
    return std::span<const int16_t>(s).subspan(at(from), at(to) - at(from));
}

// As a fraction of full scale.
double rmsOf(std::span<const int16_t> w)
{
    double sum = 0.0;
    for (const int16_t s : w) {
        sum += static_cast<double>(s) * s;
    }
    return w.empty() ? 0.0 : std::sqrt(sum / static_cast<double>(w.size())) / 32767.0;
}

// Sign changes per second: twice a pure tone's frequency, and high for noise. A pitch probe that needs no FFT.
double crossingsPerSecond(std::span<const int16_t> w, int rate = kSfxSampleRate)
{
    int crossings = 0;
    for (size_t i = 1; i < w.size(); ++i) {
        crossings += (w[i - 1] < 0) != (w[i] < 0) ? 1 : 0;
    }
    return w.size() < 2 ? 0.0 : crossings * static_cast<double>(rate) / static_cast<double>(w.size());
}

// The largest |x[i+1] - x[i]| inside the buffer, not counting the wrap from the last sample to the first.
int largestStep(const std::vector<int16_t>& s)
{
    int step = 0;
    for (size_t i = 1; i < s.size(); ++i) {
        step = std::max(step, std::abs(s[i] - s[i - 1]));
    }
    return step;
}

// The chase camera behind a kart that faces +z: looking along +z with +y up, so its right is -x.
CameraView facingPlusZ()
{
    CameraView v;
    v.eye = {0.0f, 0.0f, 0.0f};
    v.target = {0.0f, 0.0f, 1.0f};
    return v;
}

} // namespace

TEST_SUITE("game/synth") {
TEST_CASE("every effect has its table's length, sounds, peaks at most at 90% of full scale and ends without a click")
{
    for (int i = 0; i < kSfxCount; ++i) {
        CAPTURE(i);
        const auto id = static_cast<SfxId>(i);
        // int16_t samples are finite by type; synth asserts its float stage is finite before converting.
        const std::vector<int16_t> samples = synth(id, kSfxSampleRate);
        REQUIRE(samples.size() == static_cast<size_t>(kSfxSampleRate) * kSfxMilliseconds[i] / 1000);
        const int peak = peakOf(samples);
        CHECK(peak <= 32767 * 9 / 10);
        CHECK(peak >= 32767 / 4); // not silent, nor lost in a broken normalisation
        CHECK(std::abs(static_cast<int>(samples.back())) < 328);
    }
}

TEST_CASE("synth is pure: two calls give the same samples, and the rate sets the length")
{
    for (int i = 0; i < kSfxCount; ++i) {
        CAPTURE(i);
        const auto id = static_cast<SfxId>(i);
        CHECK(synth(id, kSfxSampleRate) == synth(id, kSfxSampleRate));
        CHECK(synth(id, 22050).size() == size_t{22050} * kSfxMilliseconds[i] / 1000);
    }
}

TEST_CASE("the effects differ from one another")
{
    for (int a = 0; a < kSfxCount; ++a) {
        for (int b = a + 1; b < kSfxCount; ++b) {
            CAPTURE(a);
            CAPTURE(b);
            CHECK(synth(static_cast<SfxId>(a), 8000) != synth(static_cast<SfxId>(b), 8000));
        }
    }
}

TEST_CASE("no effect is a near copy of another: any two correlate at under 0.5 over their common length")
{
    std::vector<std::vector<int16_t>> all;
    for (int i = 0; i < kSfxCount; ++i) {
        all.push_back(synth(static_cast<SfxId>(i), 8000));
    }
    for (int a = 0; a < kSfxCount; ++a) {
        for (int b = a + 1; b < kSfxCount; ++b) {
            CAPTURE(a);
            CAPTURE(b);
            const size_t n = std::min(all[a].size(), all[b].size());
            double ab = 0.0, aa = 0.0, bb = 0.0;
            for (size_t i = 0; i < n; ++i) {
                ab += static_cast<double>(all[a][i]) * all[b][i];
                aa += static_cast<double>(all[a][i]) * all[a][i];
                bb += static_cast<double>(all[b][i]) * all[b][i];
            }
            CHECK(std::fabs(ab) < 0.5 * std::sqrt(aa * bb));
        }
    }
}

TEST_CASE("every effect is heard at once: within its first 20 ms it reaches a tenth of its peak")
{
    for (int i = 0; i < kSfxCount; ++i) {
        CAPTURE(i);
        const std::vector<int16_t> s = sfx(static_cast<SfxId>(i));
        CHECK(peakOf(ms(s, 0, 20)) * 10 >= peakOf(s));
    }
}

TEST_CASE("loudness: the menu's sounds stay quiet, the sentry's round sits under the Stinger's, and the Boomer's blast "
          "is the loudest new effect")
{
    for (const SfxId ui : {SfxId::UiMove, SfxId::UiSelect, SfxId::UiBack}) {
        CAPTURE(static_cast<int>(ui));
        CHECK(peakOf(sfx(ui)) <= 32767 / 2);
    }
    CHECK(peakOf(sfx(SfxId::SentryRound)) < peakOf(sfx(SfxId::StingerRound)));
    const int blast = peakOf(sfx(SfxId::ShellBlast));
    for (int i = static_cast<int>(SfxId::ShellLob); i < kSfxCount; ++i) {
        CAPTURE(i);
        CHECK(peakOf(sfx(static_cast<SfxId>(i))) <= blast);
    }
}

TEST_CASE("the impacts are front-loaded: ShellBlast, Shatter, SentryRound and UiMove end at under a quarter of their "
          "opening loudness")
{
    for (const SfxId id : {SfxId::ShellBlast, SfxId::Shatter, SfxId::SentryRound, SfxId::UiMove}) {
        CAPTURE(static_cast<int>(id));
        const std::vector<int16_t> s = sfx(id);
        CHECK(rmsOf(part(s, 0.75, 1.0)) * 4.0 < rmsOf(part(s, 0.0, 0.25)));
    }
}

TEST_CASE("the Boomer's blast rumbles low; the frost shot, the freeze and the shatter are bright")
{
    CHECK(crossingsPerSecond(part(sfx(SfxId::ShellBlast), 0.0, 0.5)) < 1200.0);
    for (const SfxId id : {SfxId::FrostShot, SfxId::Freeze, SfxId::Shatter}) {
        CAPTURE(static_cast<int>(id));
        CHECK(crossingsPerSecond(part(sfx(id), 0.0, 0.6)) > 3000.0);
    }
}

TEST_CASE("launches rise and shots fall: OverdriveOn, PadLaunch and UiSelect go up in pitch, FrostShot and UiBack "
          "come down")
{
    for (const SfxId id : {SfxId::OverdriveOn, SfxId::PadLaunch, SfxId::UiSelect}) {
        CAPTURE(static_cast<int>(id));
        const std::vector<int16_t> s = sfx(id);
        CHECK(crossingsPerSecond(part(s, 0.55, 0.9)) > 1.3 * crossingsPerSecond(part(s, 0.05, 0.4)));
    }
    for (const SfxId id : {SfxId::FrostShot, SfxId::UiBack}) {
        CAPTURE(static_cast<int>(id));
        const std::vector<int16_t> s = sfx(id);
        CHECK(crossingsPerSecond(part(s, 0.05, 0.4)) > 1.3 * crossingsPerSecond(part(s, 0.55, 0.9)));
    }
}

TEST_CASE("the lob thumps low first, then whistles upward as the shell climbs")
{
    const std::vector<int16_t> s = sfx(SfxId::ShellLob);
    CHECK(crossingsPerSecond(ms(s, 0, 60)) < 700.0);
    CHECK(rmsOf(ms(s, 0, 60)) > rmsOf(ms(s, 150, 350)));
    const double early = crossingsPerSecond(ms(s, 120, 220));
    CHECK(early > 1000.0);
    CHECK(crossingsPerSecond(ms(s, 280, 380)) > 1.15 * early);
}

TEST_CASE("the teleport's pitch climbs and falls back; the freeze swells; the sentry locks with a click at the end")
{
    const std::vector<int16_t> warp = sfx(SfxId::Teleport);
    const double middle = crossingsPerSecond(part(warp, 0.4, 0.6));
    CHECK(middle > 1.2 * crossingsPerSecond(part(warp, 0.05, 0.3)));
    CHECK(middle > 1.2 * crossingsPerSecond(part(warp, 0.7, 0.95)));

    const std::vector<int16_t> ice = sfx(SfxId::Freeze);
    double loudest = 0.0, loudestAtMs = 0.0;
    for (double at = 0.0; at + 50.0 <= 600.0; at += 10.0) {
        if (rmsOf(ms(ice, at, at + 50.0)) > loudest) {
            loudest = rmsOf(ms(ice, at, at + 50.0));
            loudestAtMs = at;
        }
    }
    CHECK(loudestAtMs >= 100.0);

    const std::vector<int16_t> sentry = sfx(SfxId::SentryDeploy);
    CHECK(peakOf(ms(sentry, 350, 450)) * 10 >= peakOf(sentry) * 3);
}

TEST_CASE("the lava hisses: noisy all through, and it lingers rather than stopping dead")
{
    const std::vector<int16_t> s = sfx(SfxId::LavaHiss);
    CHECK(crossingsPerSecond(s) > 5000.0);
    CHECK(rmsOf(part(s, 0.6, 0.9)) > 0.15 * rmsOf(part(s, 0.05, 0.35)));
}
} // TEST_SUITE("game/synth")

TEST_SUITE("game/engine") {
TEST_CASE("the engine loop lasts a fraction of a second, peaks between 25% and 90% of full scale, and is the same "
          "twice")
{
    const std::vector<int16_t> loop = synthEngineLoop(kSfxSampleRate);
    CHECK(loop.size() >= static_cast<size_t>(kSfxSampleRate / 5));
    CHECK(loop.size() <= static_cast<size_t>(kSfxSampleRate));
    CHECK(peakOf(loop) <= 32767 * 9 / 10);
    CHECK(peakOf(loop) >= 32767 / 4);
    CHECK(loop == synthEngineLoop(kSfxSampleRate));
    CHECK(synthEngineLoop(0).empty());
}

TEST_CASE("the engine loop joins seamlessly: its last-to-first step is no larger than its largest step inside")
{
    for (const int rate : {kSfxSampleRate, 22050, 48000}) {
        CAPTURE(rate);
        const std::vector<int16_t> loop = synthEngineLoop(rate);
        REQUIRE(loop.size() > 1);
        CHECK(std::abs(loop.front() - loop.back()) <= largestStep(loop));
    }
}

TEST_CASE("the engine is a low buzz: its fundamental lies between 60 and 110 Hz, so the mixer's rates 0.6 to 1.8 run "
          "from idle to a high rev, and it is rich in harmonics")
{
    const std::vector<int16_t> loop = synthEngineLoop(kSfxSampleRate);
    REQUIRE(!loop.empty());
    // The fundamental: the lag, between 4.5 and 25 ms, at which the loop best matches itself (circularly).
    const size_t n = loop.size();
    size_t bestLag = 0;
    double best = -1.0;
    for (size_t lag = kSfxSampleRate / 220; lag <= kSfxSampleRate / 40; ++lag) {
        double sum = 0.0;
        for (size_t i = 0; i < n; ++i) {
            sum += static_cast<double>(loop[i]) * loop[(i + lag) % n];
        }
        if (sum > best) {
            best = sum;
            bestLag = lag;
        }
    }
    const double hz = static_cast<double>(kSfxSampleRate) / static_cast<double>(bestLag);
    CAPTURE(hz);
    CHECK(hz >= 60.0);
    CHECK(hz <= 110.0);
    // Its RMS frequency, rate / 2 pi x rms(step) / rms: a pure tone's is its pitch; harmonics and noise raise it.
    double steps = 0.0, level = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double step = static_cast<double>(loop[(i + 1) % n]) - loop[i];
        steps += step * step;
        level += static_cast<double>(loop[i]) * loop[i];
    }
    CHECK(kSfxSampleRate / 6.2831853 * std::sqrt(steps / level) > 2.0 * hz);
}
} // TEST_SUITE("game/engine")

TEST_SUITE("game/sfx-mix") {
TEST_CASE("a source to the camera's right pans right, to its left pans left, ahead is centred")
{
    const CameraView plusZ = facingPlusZ();
    CHECK(mixFor(plusZ, {-5.0f, 0.0f, 10.0f}).pan > 0.5f);
    CHECK(mixFor(plusZ, {5.0f, 0.0f, 10.0f}).pan < 0.5f);
    CHECK(mixFor(plusZ, {0.0f, 0.0f, 10.0f}).pan == doctest::Approx(0.5f));
    CHECK(mixFor(plusZ, {-20.0f, 0.0f, 0.0f}).pan == doctest::Approx(1.0f)); // straight to the side: all the way

    CameraView minusZ = plusZ; // turned round: now +x is on the right
    minusZ.target = {0.0f, 0.0f, -1.0f};
    CHECK(mixFor(minusZ, {5.0f, 0.0f, -10.0f}).pan > 0.5f);
    CHECK(mixFor(minusZ, {-5.0f, 0.0f, -10.0f}).pan < 0.5f);
}

TEST_CASE("volume is 1 / (1 + d / 10), falling with distance, and silent beyond 80 m")
{
    const CameraView view = facingPlusZ();
    CHECK(mixFor(view, {0.0f, 0.0f, 0.0f}).volume == doctest::Approx(1.0f));
    CHECK(mixFor(view, {0.0f, 0.0f, 10.0f}).volume == doctest::Approx(0.5f));
    float previous = 2.0f;
    for (const float d : {1.0f, 5.0f, 20.0f, 40.0f, 79.0f}) {
        CAPTURE(d);
        const float volume = mixFor(view, {0.0f, 0.0f, d}).volume;
        CHECK(volume < previous);
        CHECK(volume > 0.0f);
        previous = volume;
    }
    CHECK(mixFor(view, {0.0f, 0.0f, 80.0f}).volume == doctest::Approx(1.0f / 9.0f));
    CHECK(mixFor(view, {0.0f, 0.0f, 81.0f}).volume == 0.0f);
    CHECK(mixFor(view, {0.0f, 60.0f, -60.0f}).volume == 0.0f); // 84.9 m, above and behind
}

TEST_CASE("bad input never gives NaN: a source on the camera or a camera with no direction is centred, NaN is silent")
{
    CameraView view = facingPlusZ();
    const kr::game::SfxMix on = mixFor(view, view.eye);
    CHECK(on.pan == 0.5f);
    CHECK(on.volume == doctest::Approx(1.0f));

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const kr::game::SfxMix lost = mixFor(view, {nan, 0.0f, 0.0f});
    CHECK(lost.volume == 0.0f);
    CHECK(lost.pan == 0.5f);

    view.target = view.eye;
    const kr::game::SfxMix blind = mixFor(view, {3.0f, 0.0f, 4.0f});
    CHECK(blind.pan == 0.5f);
    CHECK(blind.volume == doctest::Approx(1.0f / 1.5f));
}
} // TEST_SUITE("game/sfx-mix")
