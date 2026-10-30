// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace kr::game {

// Walking-skeleton check (M0) that game code compiles against raylib and links
// it, without opening a window; deleted once the real renderer uses raylib.
// Returns raylib's TextLength("kart"), which is 4.
int rendererLinkProof();

} // namespace kr::game
