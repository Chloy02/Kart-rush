// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/save/Cosmetics.hpp"

#include <array>

namespace kr::game {

namespace {

// Our own names and colours (ADR-007). Paints unlock at levels 1 to 10, toppers at 1, 3, 5 and 8, wheels at 1, 4, 7.
// Standard wheels are today's hub colour (pal::kHub).
constexpr std::array<Cosmetic, 17> kCatalogue{{
    {CosmeticSlot::Paint, 0, "Seat", {}, 1},
    {CosmeticSlot::Paint, 1, "Graphite", {58, 60, 68, 255}, 2},
    {CosmeticSlot::Paint, 2, "Ivory", {236, 230, 212, 255}, 3},
    {CosmeticSlot::Paint, 3, "Lime", {150, 206, 52, 255}, 4},
    {CosmeticSlot::Paint, 4, "Cobalt", {36, 78, 168, 255}, 5},
    {CosmeticSlot::Paint, 5, "Coral", {240, 112, 96, 255}, 6},
    {CosmeticSlot::Paint, 6, "Mint", {130, 220, 180, 255}, 7},
    {CosmeticSlot::Paint, 7, "Sunflower", {250, 200, 40, 255}, 8},
    {CosmeticSlot::Paint, 8, "Plum", {112, 48, 96, 255}, 9},
    {CosmeticSlot::Paint, 9, "Silver", {188, 192, 200, 255}, 10},
    {CosmeticSlot::Topper, 0, "None", {}, 1},
    {CosmeticSlot::Topper, 1, "Fin", {230, 232, 238, 255}, 3},
    {CosmeticSlot::Topper, 2, "Antenna", {60, 62, 70, 255}, 5},
    {CosmeticSlot::Topper, 3, "Crest", {240, 180, 40, 255}, 8},
    {CosmeticSlot::Wheels, 0, "Standard", {196, 200, 210, 255}, 1},
    {CosmeticSlot::Wheels, 1, "Chunky", {90, 92, 100, 255}, 4},
    {CosmeticSlot::Wheels, 2, "Disc", {230, 200, 60, 255}, 7},
}};

// `index` if the slot has it and `level` has unlocked it, else 0.
uint8_t allowed(CosmeticSlot slot, uint8_t index, int level)
{
    for (const Cosmetic& c : kCatalogue) {
        if (c.slot == slot && c.index == index) {
            return c.unlockLevel <= level ? index : 0;
        }
    }
    return 0;
}

} // namespace

std::span<const Cosmetic> cosmetics()
{
    return kCatalogue;
}

KartLook clampLook(KartLook look, int level)
{
    return {allowed(CosmeticSlot::Paint, look.paint, level), allowed(CosmeticSlot::Topper, look.topper, level),
            allowed(CosmeticSlot::Wheels, look.wheels, level), 0};
}

} // namespace kr::game
