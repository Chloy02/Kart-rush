#pragma once

#include <raylib.h>

// Saturated candy palette (teardown section 8: low-poly, flat/soft shading,
// no outlines). Lighting multiplies these, so they are deliberately bright.
namespace r1::pal {

constexpr Color kGrassA{116, 216, 98, 255};
constexpr Color kGrassB{92, 202, 112, 255};
constexpr Color kGrassC{146, 228, 96, 255};
constexpr Color kSand{250, 224, 164, 255};
constexpr Color kWetSand{230, 198, 142, 255};
constexpr Color kWaterA{72, 204, 238, 255};
constexpr Color kWaterB{48, 170, 230, 255};
constexpr Color kStoneA{176, 168, 214, 255};
constexpr Color kStoneB{212, 204, 240, 255};
constexpr Color kStoneDark{140, 128, 186, 255};
constexpr Color kStoneWarm{236, 190, 210, 255};
constexpr Color kWoodA{230, 152, 86, 255};
constexpr Color kWoodB{198, 120, 68, 255};
constexpr Color kLeafA{58, 196, 124, 255};
constexpr Color kLeafB{126, 226, 112, 255};
constexpr Color kLava{255, 104, 36, 255};
constexpr Color kLavaHot{255, 206, 64, 255};
constexpr Color kPink{255, 105, 180, 255};
constexpr Color kMint{80, 232, 172, 255};
constexpr Color kLemon{255, 222, 62, 255};
constexpr Color kSky{92, 182, 255, 255};
constexpr Color kLilac{178, 126, 255, 255};
constexpr Color kOrange{255, 152, 52, 255};
constexpr Color kRed{255, 74, 90, 255};
constexpr Color kTeal{42, 210, 202, 255};
constexpr Color kWhite{250, 248, 244, 255};
constexpr Color kInk{52, 46, 72, 255};
constexpr Color kCandy[8] = {kPink, kMint, kLemon, kSky, kLilac, kOrange, kRed, kTeal};

} // namespace r1::pal
