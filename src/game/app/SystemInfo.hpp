// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The machine's power and frequency state, so that a frame report carries the conditions it was measured under (D21).
// Ported from R1's readSystem: read-only, from sysfs, on Linux. Elsewhere there is nothing to read.
#pragma once

#include <string>

namespace kr::game {

struct SystemSnapshot {
    bool available = false; // false off Linux: every other field is then empty or -1
    std::string kernel, platformProfile, governor, epp, noTurbo, acOnline; // a file that cannot be read is ""
    int gpuMinMhz = -1, gpuMaxMhz = -1, gpuRp0Mhz = -1, gpuBoostMhz = -1;  // the i915's; -1 if there is none
};

[[nodiscard]] SystemSnapshot readSystem();
// The i915's current frequency in MHz (0: idle); -1 if unavailable.
[[nodiscard]] int readGpuActualMhz();

} // namespace kr::game
