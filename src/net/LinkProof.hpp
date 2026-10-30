// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace kr::net {

// Walking-skeleton check (M0) that kr_net compiles against ENet and links it;
// deleted once the real transport uses ENet. True when ENet initialises.
bool transportLinkProof();

} // namespace kr::net
