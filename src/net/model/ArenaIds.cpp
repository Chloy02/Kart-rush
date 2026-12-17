// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/model/ArenaIds.hpp"

#include "sim/world/Arenas.hpp"
#include "sim/world/ProvingGrounds.hpp"

#include <array>

namespace kr::net {

namespace {

// sim::Arenas' rows (M6 D17): LobbyWireTest holds each name and maker to sim::arenaName and sim::arenaDef.
constexpr std::array kArenas = {
    ArenaEntry{0, "proving-grounds", &sim::provingGrounds},
    ArenaEntry{1, "lava-isle", &sim::lavaIsle},
    ArenaEntry{2, "sky-docks", &sim::skyDocks},
    ArenaEntry{3, "lock-yard", &sim::lockYard}, // v1.2, protocol 6
};
static_assert(kArenas.size() == static_cast<std::size_t>(sim::kArenaCount), "one row per sim::ArenaId");

} // namespace

std::span<const ArenaEntry> arenaTable()
{
    return kArenas;
}

std::optional<sim::ArenaDef> arenaForId(uint8_t id)
{
    if (id >= sim::kArenaCount) {
        return std::nullopt;
    }
    return sim::arenaDef(static_cast<sim::ArenaId>(id));
}

std::optional<uint8_t> arenaIdForName(std::string_view name)
{
    const std::optional<sim::ArenaId> id = sim::parseArenaName(name);
    if (!id) {
        return std::nullopt;
    }
    return static_cast<uint8_t>(*id);
}

} // namespace kr::net
