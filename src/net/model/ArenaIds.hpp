// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The arenas' ids on the wire (M5 D8): a u8 in StartMatch, Welcome, LobbySettings and discovery replies, and the names
// kartrush-server's --arenas takes. One table, so every end resolves an id the same way; an id not in it fails to
// decode. Since M6 (D17) it is sim::Arenas' registry: the id is sim::ArenaId and the name its kebab name, so ids 1 and
// 2 are Lava Isle and Sky Docks, and since v1.2 (protocol 6) id 3 is Lock Yard; an id never changes its arena.
#pragma once

#include "sim/world/ArenaDef.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace kr::net {

struct ArenaEntry {
    uint8_t id;
    std::string_view name; // as --arenas spells it
    sim::ArenaDef (*make)();
};

// In id order, from 0: {0, "proving-grounds", sim::provingGrounds}, {1, "lava-isle", ...}, {2, "sky-docks", ...},
// {3, "lock-yard", ...}.
[[nodiscard]] std::span<const ArenaEntry> arenaTable();
// The arena with this id, built; nullopt for an id not in the table.
[[nodiscard]] std::optional<sim::ArenaDef> arenaForId(uint8_t id);
// The id of the arena with this exact name; nullopt for a name not in the table.
[[nodiscard]] std::optional<uint8_t> arenaIdForName(std::string_view name);

} // namespace kr::net
