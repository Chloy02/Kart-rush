// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// XP and levels (M6 D22): awarded once per match, at the results, for practice and online alike. Cosmetic only: a level
// unlocks looks in the garage (D23) and nothing else.
#pragma once

#include <cstdint>

namespace kr::game {

// How the local player's match went. A win includes a shared first place.
struct MatchResult {
    int kills = 0;
    bool finished = false, won = false;
};

// 20 for finishing, 10 per kill (at most 20 kills count), and 30 for a win.
[[nodiscard]] int matchXp(const MatchResult& r);

// The level `xp` in total reaches: level L needs 50 L (L - 1) XP, so 1 at 0, 2 at 100, 3 at 300; at most 20.
[[nodiscard]] int levelForXp(uint32_t xp);

} // namespace kr::game
