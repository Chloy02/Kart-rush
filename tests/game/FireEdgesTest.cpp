// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Fire's per-tick edges from the frame's level and a press latch (M3 Task 8, D24).
#include "game/app/FireEdges.hpp"

#include "net/model/InputPipeline.hpp"
#include "sim/SimTypes.hpp"

#include <cstdint>
#include <doctest/doctest.h>

using kr::game::FireEdges;
using kr::sim::InputCmd;
using kr::sim::kFireHeld;
using kr::sim::kFirePressed;
using kr::sim::kFireReleased;

namespace {

constexpr InputCmd kUp{10, -20, 0, 0};
constexpr InputCmd kDown{10, -20, kFireHeld, 0};

// next(), checking that every result is canonical and keeps the levels' steer and throttle.
InputCmd tick(FireEdges& f, InputCmd levels, bool latched)
{
    const InputCmd r = f.next(levels, latched);
    CHECK(kr::net::canonicalInput(r) == r);
    CHECK(r.steer == levels.steer);
    CHECK(r.throttle == levels.throttle);
    return r;
}

} // namespace

TEST_SUITE("game/fire-edges") {
TEST_CASE("a 3-tick hold gives Pressed|Held, Held, Held, then Released with charge 3")
{
    FireEdges f;
    CHECK(tick(f, kDown, true).buttons == (kFirePressed | kFireHeld));
    CHECK(tick(f, kDown, false).buttons == kFireHeld);
    CHECK(tick(f, kDown, false).buttons == kFireHeld);
    const InputCmd up = tick(f, kUp, false);
    CHECK(up.buttons == kFireReleased);
    CHECK(up.charge == 3);
    CHECK(tick(f, kUp, false).buttons == 0);
}

TEST_CASE("a tap inside one tick gives Pressed|Held, then Released with charge 1")
{
    FireEdges f;
    CHECK(tick(f, kUp, true).buttons == (kFirePressed | kFireHeld));
    const InputCmd up = tick(f, kUp, false);
    CHECK(up.buttons == kFireReleased);
    CHECK(up.charge == 1);
    CHECK(tick(f, kUp, false) == kUp);
}

TEST_CASE("nothing pressed gives no fire bits, and a level without a latch still presses once")
{
    FireEdges f;
    CHECK(tick(f, kUp, false) == kUp);
    CHECK(tick(f, kDown, false).buttons == (kFirePressed | kFireHeld));
    CHECK(tick(f, kDown, false).buttons == kFireHeld);
}

TEST_CASE("the charge saturates at 255")
{
    FireEdges f;
    static_cast<void>(tick(f, kDown, true));
    for (int i = 0; i < 300; ++i) {
        static_cast<void>(tick(f, kDown, false));
    }
    const InputCmd up = tick(f, kUp, false);
    CHECK(up.buttons == kFireReleased);
    CHECK(up.charge == 255);
}

TEST_CASE("released and pressed again inside one tick: the old hold is released and a new one pressed")
{
    FireEdges f;
    static_cast<void>(tick(f, kDown, true));
    static_cast<void>(tick(f, kDown, false));
    const InputCmd again = tick(f, kDown, true);
    CHECK(again.buttons == (kFireReleased | kFirePressed | kFireHeld));
    CHECK(again.charge == 2);
    const InputCmd up = tick(f, kUp, false);
    CHECK(up.buttons == kFireReleased);
    CHECK(up.charge == 1);
}
} // TEST_SUITE("game/fire-edges")
