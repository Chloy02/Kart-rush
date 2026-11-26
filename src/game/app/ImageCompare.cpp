// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/app/ImageCompare.hpp"

#include "core/Log.hpp"
#include "game/app/Automation.hpp" // jsonString

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <raylib.h>
#include <string>
#include <system_error>

namespace kr::game {

std::optional<ImageDiff> compareRgba(std::span<const uint8_t> a, std::span<const uint8_t> b, int width, int height,
                                     PixelRegion region, int threshold)
{
    if (width <= 0 || height <= 0) {
        return std::nullopt;
    }
    const size_t bytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
    if (a.size() != bytes || b.size() != bytes) {
        return std::nullopt;
    }
    if (region.w == 0 || region.h == 0) {
        region = {0, 0, width, height};
    }
    if (region.x < 0 || region.y < 0 || region.w < 0 || region.h < 0 || region.x > width - region.w ||
        region.y > height - region.h) {
        return std::nullopt;
    }
    ImageDiff d;
    d.pixels = static_cast<int64_t>(region.w) * region.h;
    int64_t sum = 0;
    for (int y = region.y; y < region.y + region.h; ++y) {
        const size_t row = (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(region.x)) * 4;
        for (size_t i = row; i < row + static_cast<size_t>(region.w) * 4; i += 4) {
            int worst = 0;
            for (size_t c = i; c < i + 4; ++c) {
                const int diff = std::abs(static_cast<int>(a[c]) - static_cast<int>(b[c]));
                sum += c < i + 3 ? diff : 0; // the mean is over R, G and B: a screenshot's alpha is always 255
                worst = std::max(worst, diff);
            }
            d.overThreshold += worst > threshold ? 1 : 0;
            d.maxChannelDiff = std::max(d.maxChannelDiff, worst);
        }
    }
    d.meanAbsDiff = static_cast<double>(sum) / static_cast<double>(d.pixels * 3);
    return d;
}

bool goldenPass(const ImageDiff& d, bool exact)
{
    if (exact) {
        return d.maxChannelDiff == 0;
    }
    return static_cast<double>(d.overThreshold) <= kGoldenMaxOverFraction * static_cast<double>(d.pixels) &&
           d.meanAbsDiff <= kGoldenMaxMeanAbsDiff;
}

namespace {

// "x,y,w,h" as four integers, and nothing else.
bool parseRegion(std::string_view text, PixelRegion& out)
{
    std::array<int*, 4> fields{&out.x, &out.y, &out.w, &out.h};
    const char* p = text.data();
    const char* const end = text.data() + text.size();
    for (size_t i = 0; i < fields.size(); ++i) {
        if (i > 0) {
            if (p == end || *p != ',') {
                return false;
            }
            ++p;
        }
        const auto [next, status] = std::from_chars(p, end, *fields[i]);
        if (status != std::errc{}) {
            return false;
        }
        p = next;
    }
    return p == end;
}

// An image loaded as RGBA8, unloaded when it goes.
struct LoadedImage {
    ::Image image{};
    LoadedImage() = default;
    LoadedImage(const LoadedImage&) = delete;
    LoadedImage& operator=(const LoadedImage&) = delete;
    ~LoadedImage()
    {
        if (image.data != nullptr) {
            UnloadImage(image);
        }
    }
    bool load(const std::string& path)
    {
        image = LoadImage(path.c_str());
        if (image.data == nullptr || image.width <= 0 || image.height <= 0) {
            return false;
        }
        ImageFormat(&image, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
        return image.format == PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
    }
    [[nodiscard]] std::span<const uint8_t> pixels() const
    {
        return {static_cast<const uint8_t*>(image.data),
                static_cast<size_t>(image.width) * static_cast<size_t>(image.height) * 4};
    }
};

std::string fixed4(double value)
{
    std::array<char, 32> text{};
    const auto [end, status] =
        std::to_chars(text.data(), text.data() + text.size(), value, std::chars_format::fixed, 4);
    return status == std::errc{} ? std::string(text.data(), end) : "null";
}

} // namespace

int runCompareImages(std::span<const std::string_view> args)
{
    constexpr const char* kUsage = "usage: kartrush --compare-images A.png B.png [--region x,y,w,h] [--exact]";
    if (args.size() < 2) {
        KR_LOG_ERROR("%s", kUsage);
        return 2;
    }
    PixelRegion region;
    bool exact = false;
    for (size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--exact") {
            exact = true;
        } else if (args[i] == "--region" && i + 1 < args.size() && parseRegion(args[i + 1], region)) {
            ++i;
        } else {
            KR_LOG_ERROR("--compare-images: bad argument %.*s (%s)", static_cast<int>(args[i].size()), args[i].data(),
                         kUsage);
            return 2;
        }
    }

    SetTraceLogLevel(LOG_NONE); // raylib logs to stdout, which carries the JSON; a failed load is reported below
    std::array<LoadedImage, 2> images;
    for (size_t i = 0; i < images.size(); ++i) {
        const std::string path(args[i]);
        if (!images[i].load(path)) {
            KR_LOG_ERROR("--compare-images: cannot read %s as an image", path.c_str());
            return 2;
        }
    }
    const ::Image& a = images[0].image;
    const ::Image& b = images[1].image;
    if (a.width != b.width || a.height != b.height) {
        std::printf("{\"error\":%s,\"pass\":false}\n",
                    jsonString("the sizes differ: " + std::to_string(a.width) + "x" + std::to_string(a.height) +
                               " and " + std::to_string(b.width) + "x" + std::to_string(b.height))
                        .c_str());
        return 1;
    }
    const std::optional<ImageDiff> d =
        compareRgba(images[0].pixels(), images[1].pixels(), a.width, a.height, region, kGoldenThreshold);
    if (!d) {
        KR_LOG_ERROR("--compare-images: the region %d,%d,%d,%d is not inside the %dx%d images", region.x, region.y,
                     region.w, region.h, a.width, a.height);
        return 2;
    }
    const bool pass = goldenPass(*d, exact);
    const std::string json =
        "{\"width\":" + std::to_string(a.width) + ",\"height\":" + std::to_string(a.height) +
        ",\"pixels\":" + std::to_string(d->pixels) + ",\"over_threshold\":" + std::to_string(d->overThreshold) +
        ",\"max_channel_diff\":" + std::to_string(d->maxChannelDiff) + ",\"mean_abs_diff\":" + fixed4(d->meanAbsDiff) +
        ",\"exact\":" + (exact ? "true" : "false") + ",\"pass\":" + (pass ? "true" : "false") + "}\n";
    std::fputs(json.c_str(), stdout);
    return pass ? 0 : 1;
}

} // namespace kr::game
