// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Image comparison for the off-screen goldens (D14), and the --compare-images headless mode that
// scripts/test-offscreen.sh runs on the screenshots. The counts are on plain buffers, so tests need no raylib (P6).
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace kr::game {

// The images are RGBA8, rows top to bottom.
struct PixelRegion {
    int x = 0, y = 0, w = 0, h = 0; // whole pixels; w or h of 0 means the whole image
};

struct ImageDiff {
    int64_t pixels = 0;        // compared: the region's
    int64_t overThreshold = 0; // pixels with a channel that differs by more than the threshold
    int maxChannelDiff = 0;    // over every channel of the region, alpha included
    double meanAbsDiff = 0; // per colour channel (R, G, B) of the region; alpha is left out, as a screenshot's is 255
};

// nullopt when a buffer doesn't hold width x height RGBA8 pixels, the two sizes differ, or the region is not inside
// the image.
[[nodiscard]] std::optional<ImageDiff> compareRgba(std::span<const uint8_t> a, std::span<const uint8_t> b, int width,
                                                   int height, PixelRegion region, int threshold);

// D14: a golden passes when at most 0.5% of its pixels differ by more than 24 in a channel, and the mean absolute
// difference per colour channel is at most 2.0. Both limits must hold.
inline constexpr int kGoldenThreshold = 24;
inline constexpr double kGoldenMaxOverFraction = 0.005, kGoldenMaxMeanAbsDiff = 2.0;

// The pass rule: D14's two limits, or with `exact`, no difference in any channel.
[[nodiscard]] bool goldenPass(const ImageDiff& d, bool exact);

// kartrush --compare-images A.png B.png [--region x,y,w,h] [--exact]: loads both with raylib's LoadImage (no window),
// prints the diff as JSON, and exits 0 for a pass under D14's tolerance (or identity with --exact), 1 for a fail (two
// sizes are a fail), 2 for a usage error or an unreadable file.
int runCompareImages(std::span<const std::string_view> args);

} // namespace kr::game
