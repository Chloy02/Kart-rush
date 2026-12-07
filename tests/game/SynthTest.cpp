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
#include <vector>

using kr::core::Vec3;
using kr::game::CameraView;
using kr::game::kSfxCount;
using kr::game::kSfxMilliseconds;
using kr::game::kSfxSampleRate;
using kr::game::mixFor;
using kr::game::SfxId;
using kr::game::synth;

namespace {

int peakOf(const std::vector<int16_t>& samples)
{
    int peak = 0;
    for (const int16_t s : samples) {
        peak = std::max(peak, std::abs(static_cast<int>(s)));
    }
    return peak;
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
} // TEST_SUITE("game/synth")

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
