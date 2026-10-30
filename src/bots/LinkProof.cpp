// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "bots/LinkProof.hpp"

#include <Recast.h>

namespace kr::bots {

bool navLinkProof()
{
    // Every Recast build step reports through a context. Its vtable lives in
    // Recast's library, so constructing one links the class as well as the
    // free function below. (false: no logging or timers.)
    const rcContext context(false);

    const float boxMin[3] = {0.0f, 0.0f, 0.0f};
    const float boxMax[3] = {1.0f, 1.0f, 1.0f};
    const float cellSize = 0.25f; // exact in binary, so 1 m is exactly 4 cells
    int width = 0;
    int height = 0;
    rcCalcGridSize(boxMin, boxMax, cellSize, &width, &height);
    return width == 4 && height == 4;
}

} // namespace kr::bots
