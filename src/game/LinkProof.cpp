// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/LinkProof.hpp"

#include <raylib.h>

namespace kr::game {

int rendererLinkProof()
{
    // TextLength is plain string code, so it proves the link without a window or GPU.
    return static_cast<int>(TextLength("kart"));
}

} // namespace kr::game
