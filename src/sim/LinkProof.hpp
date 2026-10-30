// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace kr::sim {

// Walking-skeleton check (M0) that kr_sim compiles against Jolt and links it;
// deleted once real simulation code uses Jolt. True when Jolt creates a box shape.
bool physicsLinkProof();

} // namespace kr::sim
