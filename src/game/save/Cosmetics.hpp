// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The garage (M6 D23): a kart's look, and the catalogue of original cosmetics it is chosen from, each unlocked at a
// level. Cosmetic only (spec D7). Data, so the menus, the save and the kart mesh all read one table.
#pragma once

#include "game/render/MeshData.hpp"

#include <cstdint>
#include <span>
#include <string_view>

namespace kr::game {

// What a kart wears: an index into each slot's catalogue, 0 the default. 4 bytes, so it travels in the roster as is
// (D17). The default look is today's kart, byte for byte (D7).
struct KartLook {
    uint8_t paint = 0, topper = 0, wheels = 0, reserved = 0;
    friend bool operator==(const KartLook&, const KartLook&) = default;
};
static_assert(sizeof(KartLook) == 4);

enum class CosmeticSlot : uint8_t { Paint, Topper, Wheels };

// One entry of the catalogue. `colour` is the paint's body colour, or the topper's or the wheels' main colour; Seat
// (paint 0) has none of its own, as it keeps the seat's colour.
struct Cosmetic {
    CosmeticSlot slot;
    uint8_t index;
    std::string_view name;
    Rgba8 colour;
    uint8_t unlockLevel;
};

// Every cosmetic, slot by slot (Paint, Topper, Wheels), each slot in index order from 0, which unlocks at level 1.
[[nodiscard]] std::span<const Cosmetic> cosmetics();

// `look` with every slot that is locked at `level`, or that the catalogue does not have, set to 0, and `reserved` 0.
[[nodiscard]] KartLook clampLook(KartLook look, int level);

} // namespace kr::game
