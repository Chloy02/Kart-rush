// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace kr::bots {

// Walking-skeleton check (M0) that kr_bots compiles against Recast and links it;
// deleted once real navigation code uses Recast. True when Recast sizes the grid
// of a 1 m box correctly.
bool navLinkProof();

} // namespace kr::bots
