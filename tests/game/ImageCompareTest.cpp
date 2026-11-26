// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Image comparison for the goldens (D14): the counts on RGBA8 buffers, and --compare-images' usage errors.
#include "game/app/ImageCompare.hpp"

#include <cstddef>
#include <cstdint>
#include <doctest/doctest.h>
#include <optional>
#include <string_view>
#include <vector>

using namespace kr::game;
using doctest::Approx;

namespace {

constexpr int kW = 4, kH = 3;

// A kW x kH image whose bytes all differ, so that a comparison of the wrong bytes shows.
std::vector<uint8_t> image()
{
    std::vector<uint8_t> pixels(static_cast<size_t>(kW) * kH * 4);
    for (size_t i = 0; i < pixels.size(); ++i) {
        pixels[i] = static_cast<uint8_t>(40 + 3 * i);
    }
    return pixels;
}

uint8_t& channel(std::vector<uint8_t>& pixels, int x, int y, int c)
{
    return pixels[(static_cast<size_t>(y) * kW + static_cast<size_t>(x)) * 4 + static_cast<size_t>(c)];
}

} // namespace

TEST_SUITE("game/image-compare") {

TEST_CASE("identical buffers give no difference")
{
    const std::vector<uint8_t> a = image();
    const std::optional<ImageDiff> d = compareRgba(a, a, kW, kH, {}, 24);
    REQUIRE(d);
    CHECK(d->pixels == kW * kH);
    CHECK(d->overThreshold == 0);
    CHECK(d->maxChannelDiff == 0);
    CHECK(d->meanAbsDiff == 0.0);
}

TEST_CASE("one pixel off by 30 counts once, with maxChannelDiff 30")
{
    const std::vector<uint8_t> a = image();
    std::vector<uint8_t> b = a;
    channel(b, 2, 1, 1) = static_cast<uint8_t>(channel(b, 2, 1, 1) + 30); // green
    channel(b, 2, 1, 2) = static_cast<uint8_t>(channel(b, 2, 1, 2) - 10); // and blue, of the same pixel
    const std::optional<ImageDiff> d = compareRgba(a, b, kW, kH, {}, 24);
    REQUIRE(d);
    CHECK(d->pixels == kW * kH);
    CHECK(d->overThreshold == 1);
    CHECK(d->maxChannelDiff == 30);
    CHECK(d->meanAbsDiff == Approx(40.0 / (kW * kH * 3))); // over R, G and B
    // A difference at the threshold is not over it.
    const std::optional<ImageDiff> loose = compareRgba(a, b, kW, kH, {}, 30);
    REQUIRE(loose);
    CHECK(loose->overThreshold == 0);
    CHECK(loose->maxChannelDiff == 30);
}

TEST_CASE("the region limits the comparison")
{
    const std::vector<uint8_t> a = image();
    std::vector<uint8_t> b = a;
    channel(b, 0, 0, 0) = static_cast<uint8_t>(channel(b, 0, 0, 0) + 100); // outside the region
    channel(b, 3, 2, 3) = static_cast<uint8_t>(channel(b, 3, 2, 3) - 50);  // its last pixel's alpha
    channel(b, 1, 1, 0) = static_cast<uint8_t>(channel(b, 1, 1, 0) + 6);   // and a small colour difference
    const std::optional<ImageDiff> d = compareRgba(a, b, kW, kH, {1, 1, 3, 2}, 24);
    REQUIRE(d);
    CHECK(d->pixels == 6);
    CHECK(d->overThreshold == 1);
    CHECK(d->maxChannelDiff == 50);                 // alpha counts here, and in overThreshold,
    CHECK(d->meanAbsDiff == Approx(6.0 / (6 * 3))); // but not in the mean
    // The pixel outside is the only difference in a region that leaves out the last one.
    const std::optional<ImageDiff> corner = compareRgba(a, b, kW, kH, {0, 0, 1, 1}, 24);
    REQUIRE(corner);
    CHECK(corner->pixels == 1);
    CHECK(corner->maxChannelDiff == 100);
    // w or h of 0 is the whole image.
    const std::optional<ImageDiff> whole = compareRgba(a, b, kW, kH, {1, 1, 0, 2}, 24);
    REQUIRE(whole);
    CHECK(whole->pixels == kW * kH);
    CHECK(whole->overThreshold == 2);
}

TEST_CASE("D14's pass rule needs both caps: over-threshold at most 0.5% AND mean at most 2.0")
{
    constexpr int64_t kPixels = 640 * 360; // the goldens' size: 0.5% of it is 1,152 pixels
    constexpr int64_t kMostOver = 1152;
    const auto diff = [](int64_t over, double mean, int maxChannel = 40) {
        ImageDiff d;
        d.pixels = kPixels;
        d.overThreshold = over;
        d.maxChannelDiff = maxChannel;
        d.meanAbsDiff = mean;
        return d;
    };
    CHECK(goldenPass(diff(0, 0.0), false));
    CHECK(goldenPass(diff(kMostOver, 2.0), false));            // both exactly at their caps
    CHECK_FALSE(goldenPass(diff(kMostOver + 1, 0.0), false));  // the pixel cap alone
    CHECK_FALSE(goldenPass(diff(0, 2.01), false));             // the mean cap alone
    CHECK_FALSE(goldenPass(diff(kMostOver + 1, 2.01), false)); // both over
    // --exact ignores the caps: only a difference of any size fails it.
    CHECK(goldenPass(diff(kMostOver + 1, 9.0, 0), true));
    CHECK_FALSE(goldenPass(diff(0, 0.0, 1), true));
}

TEST_CASE("a size mismatch, or a region outside the image, gives nullopt")
{
    const std::vector<uint8_t> a = image();
    std::vector<uint8_t> shorter = a;
    shorter.pop_back();
    CHECK_FALSE(compareRgba(a, shorter, kW, kH, {}, 24));
    CHECK_FALSE(compareRgba(shorter, a, kW, kH, {}, 24));
    CHECK_FALSE(compareRgba(a, a, kW + 1, kH, {}, 24));
    CHECK_FALSE(compareRgba(a, a, kW - 1, kH, {}, 24)); // more bytes than width x height pixels
    CHECK_FALSE(compareRgba(a, a, 0, 0, {}, 24));
    CHECK_FALSE(compareRgba(a, a, kW, kH, {2, 0, 3, 1}, 24));  // past the right edge
    CHECK_FALSE(compareRgba(a, a, kW, kH, {0, 2, 1, 2}, 24));  // past the bottom
    CHECK_FALSE(compareRgba(a, a, kW, kH, {-1, 0, 1, 1}, 24)); // before the left
}

TEST_CASE("--compare-images: usage errors and unreadable files exit 2")
{
    using Args = std::vector<std::string_view>;
    CHECK(runCompareImages(Args{}) == 2);
    CHECK(runCompareImages(Args{"a.png"}) == 2);
    CHECK(runCompareImages(Args{"a.png", "b.png", "--region"}) == 2);
    CHECK(runCompareImages(Args{"a.png", "b.png", "--region", "1,2,3"}) == 2);
    CHECK(runCompareImages(Args{"a.png", "b.png", "--region", "1,2,3,x"}) == 2);
    CHECK(runCompareImages(Args{"a.png", "b.png", "--frobnicate"}) == 2);
    CHECK(runCompareImages(Args{"/nonexistent/a.png", "/nonexistent/b.png"}) == 2);
}

} // TEST_SUITE("game/image-compare")
