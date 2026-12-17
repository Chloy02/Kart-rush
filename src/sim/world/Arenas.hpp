// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The arena registry (M6 D3): one id per arena, the same on every peer and on the wire (M5's lobby and Welcome carry
// it as a u8), and its kebab name, which is the ArenaDef's name. Presentation may include it.
#pragma once

#include "sim/kart/HandlingDef.hpp"
#include "sim/world/ArenaDef.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace kr::sim {

enum class ArenaId : uint8_t { ProvingGrounds = 0, LavaIsle = 1, SkyDocks = 2, LockYard = 3 }; // LockYard: v1.2
inline constexpr int kArenaCount = 4;

// The arena's definition. A value no arena has gives an empty ArenaDef, which validateArena rejects.
[[nodiscard]] ArenaDef arenaDef(ArenaId id);
// The id whose kebab name is exactly `kebab` ("lava-isle"); anything else, "lava_isle" included, is nullopt.
[[nodiscard]] std::optional<ArenaId> parseArenaName(std::string_view kebab);
// "proving-grounds", "lava-isle", "sky-docks", "lock-yard": arenaDef(id).name. "" for a value no arena has.
[[nodiscard]] std::string_view arenaName(ArenaId id);
// "Proving Grounds", "Lava Isle", "Sky Docks", "Lock Yard", for menus. "" for a value no arena has.
[[nodiscard]] std::string_view arenaTitle(ArenaId id);

// The two M6 arenas, built in LavaIsle.cpp and SkyDocks.cpp (original layouts; see D8).
[[nodiscard]] ArenaDef lavaIsle();
[[nodiscard]] ArenaDef skyDocks();
// v1.2's hazard-free arena, built in LockYard.cpp (original layout; the arena report's P2-1).
[[nodiscard]] ArenaDef lockYard();

// "" or the first problem, naming what it is about ("spawn 3", "loot point 4", "teleporter 0", "prop 1"):
//   - 10 to 16 loot points;
//   - each of the 8 spawns and every loot point has floor within 2.5 m under it (a PhysicsWorld cast from 2 m up hits
//     a surface facing up), and neither it nor a kart's centre on it (+ rideHeight) is inside any feature box;
//   - every loot point is at least 3 m from every spawn;
//   - every teleporter's exit stands as a spawn does: floor under it, and neither it nor a kart's centre on it is
//     inside any feature box (so none is inside a teleporter box);
//   - every prop stands inside the arena's footprint (the x-z bounds of its parts).
// Builds a PhysicsWorld of the arena. Holds a ScopedSimFpState.
[[nodiscard]] std::string validateArena(const ArenaDef& a, const HandlingDef& h);

} // namespace kr::sim
