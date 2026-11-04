// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/WorldState.hpp"

#include "core/FpEnv.hpp"
#include "core/Rng.hpp"

#include <cstring>

namespace kr::sim {

WorldState emptyWorld(uint64_t matchSeed)
{
    // Nothing here rounds yet, but every entry point that writes sim state pins MXCSR, so that none is forgotten when
    // one starts to.
    const core::ScopedSimFpState fpState;
    WorldState w;
    // Bytes, not WorldState{}: that one's kart quaternions are the identity. The cast to void* says the class is
    // bypassed on purpose, which it may be, as WorldState is trivially copyable (and quiets GCC's -Wclass-memaccess).
    std::memset(static_cast<void*>(&w), 0, sizeof w);
    const core::Rng rng(matchSeed, kSimRngStream);
    w.rngState = rng.state();
    w.rngInc = rng.increment();
    return w;
}

} // namespace kr::sim
