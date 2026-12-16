// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/save/Progression.hpp"

#include <algorithm>

namespace kr::game {

namespace {

constexpr int kMaxLevel = 20;
constexpr int kMaxKillsCounted = 20;

} // namespace

int matchXp(const MatchResult& r)
{
    return (r.finished ? 20 : 0) + 10 * std::clamp(r.kills, 0, kMaxKillsCounted) + (r.won ? 30 : 0);
}

int levelForXp(uint32_t xp)
{
    int level = 1;
    // Level L + 1 needs 50 (L + 1) L in total; at most 50 x 20 x 19, so no overflow.
    while (level < kMaxLevel && xp >= 50u * static_cast<uint32_t>(level + 1) * static_cast<uint32_t>(level)) {
        ++level;
    }
    return level;
}

} // namespace kr::game
