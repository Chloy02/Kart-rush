// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The colours of the arena and the karts (D18, D19), and two helpers to derive more. Our own values: sRGB bytes, which
// the scene shader multiplies by the light. Kept apart from the builders so a later look pass edits one file.
#pragma once

#include "game/render/MeshData.hpp"

#include <algorithm>
#include <array>
#include <cstdint>

namespace kr::game::pal {

// Each channel times `f`, clamped to a byte.
[[nodiscard]] constexpr Rgba8 shade(Rgba8 c, float f)
{
    const auto ch = [f](uint8_t v) {
        return static_cast<uint8_t>(std::clamp(static_cast<float>(v) * f, 0.0f, 255.0f));
    };
    return {ch(c.r), ch(c.g), ch(c.b), c.a};
}

// `a` at t = 0, `b` at t = 1.
[[nodiscard]] constexpr Rgba8 mix(Rgba8 a, Rgba8 b, float t)
{
    const auto ch = [t](uint8_t x, uint8_t y) {
        const float v = static_cast<float>(x) + (static_cast<float>(y) - static_cast<float>(x)) * t;
        return static_cast<uint8_t>(std::clamp(v, 0.0f, 255.0f));
    };
    return {ch(a.r, b.r), ch(a.g, b.g), ch(a.b, b.b), ch(a.a, b.a)};
}

// One colour per seat: red, blue, yellow, green, orange, violet, aqua, pink.
inline constexpr std::array<Rgba8, 8> kSeatColors{{{222, 58, 48, 255},
                                                   {46, 104, 218, 255},
                                                   {246, 196, 36, 255},
                                                   {58, 168, 82, 255},
                                                   {240, 128, 32, 255},
                                                   {146, 80, 204, 255},
                                                   {36, 186, 198, 255},
                                                   {236, 104, 170, 255}}};

// The kart's fixed parts.
inline constexpr Rgba8 kTyre{40, 38, 46, 255}, kHub{196, 200, 210, 255}, kSeat{54, 50, 62, 255},
    kVisor{30, 34, 48, 255};

// The floor's two-tone checker, and the two tones of a flat strip's stripes.
inline constexpr Rgba8 kFloorA{124, 168, 104, 255}, kFloorB{108, 152, 92, 255};
inline constexpr Rgba8 kStripeA{214, 208, 188, 255}, kStripeB{172, 166, 150, 255};
// Gravel: three tones, from its rows.
inline constexpr std::array<Rgba8, 3> kGravel{{{150, 138, 122, 255}, {124, 114, 102, 255}, {170, 158, 140, 255}}};
// The separate floor tiles, alternating.
inline constexpr Rgba8 kTileA{232, 204, 140, 255}, kTileB{196, 124, 92, 255};
// A ramp's paint runs from the gentlest ramp's to the steepest's.
inline constexpr Rgba8 kRampGentle{246, 214, 64, 255}, kRampSteep{226, 74, 52, 255};
// The bridge: planks on top, darker wood under and at the edges.
inline constexpr Rgba8 kPlankA{182, 128, 80, 255}, kPlankB{164, 112, 68, 255}, kWoodDark{112, 78, 50, 255};
// Walls of two stones, alternating, and their capping.
inline constexpr Rgba8 kStoneA{150, 146, 160, 255}, kStoneB{126, 122, 140, 255};
// Rails: white sides, red tops. Anything else that is a block: concrete.
inline constexpr Rgba8 kRailSide{240, 240, 236, 255}, kRailTop{214, 62, 58, 255};
inline constexpr Rgba8 kBlockSide{170, 166, 158, 255}, kBlockTop{196, 192, 184, 255};

// The one hazard treatment (v1.1 P0-1), kept for lethal surfaces alone and the same in every arena: lava's top in
// stripes of two molten tones, and a band of hot and dark stripes along every edge that drops into lava or the void,
// so that it reads without colour vision too.
inline constexpr Rgba8 kHazardHot{255, 92, 24, 255}, kHazardGlow{255, 152, 40, 255}, kHazardDark{46, 26, 30, 255};

} // namespace kr::game::pal
