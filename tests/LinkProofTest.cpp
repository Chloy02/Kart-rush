// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// One case per vendored engine library: each proves that the library compiles,
// links and runs on this platform (Wine included). Deleted with the link proofs.
// Jolt has none any more: PhysicsWorld (M1 Task 2) builds and queries a real
// Jolt world, and its tests are the Jolt link proof. Nor has raylib (M2 Task 1a):
// kr_tests links the game library, kr_game, and its tests are raylib's proof.
#include "bots/LinkProof.hpp"

#include "net/LinkProof.hpp"

#include <doctest/doctest.h>

TEST_SUITE("linkproof/linkproof") {
TEST_CASE("ENet links: the library initialises and shuts down")
{
    CHECK(kr::net::transportLinkProof());
}

TEST_CASE("Recast links: the grid of a 1 m box is sized")
{
    CHECK(kr::bots::navLinkProof());
}
} // TEST_SUITE("linkproof/linkproof")
