// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/LinkProof.hpp"

#include <enet/enet.h>

namespace kr::net {

bool transportLinkProof()
{
    if (enet_initialize() != 0) {
        return false;
    }
    enet_deinitialize();
    return true;
}

} // namespace kr::net
