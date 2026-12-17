// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// M6's game contracts (Task 2): the parts written completely now, so that the later tasks code against fixed values.
// The cosmetics catalogue (D23), the default key bindings and the reserved keys (D20), the XP rules (D22), the new
// effect ids and the practice setup's defaults.
#include "game/app/PracticeSetup.hpp"
#include "game/audio/Synth.hpp"
#include "game/save/Cosmetics.hpp"
#include "game/save/Progression.hpp"
#include "game/save/Settings.hpp"

#include <array>
#include <cstdint>
#include <doctest/doctest.h>
#include <limits>
#include <string_view>

using kr::game::Bindable;
using kr::game::clampLook;
using kr::game::Cosmetic;
using kr::game::cosmetics;
using kr::game::CosmeticSlot;
using kr::game::defaultBindings;
using kr::game::KartLook;
using kr::game::KeyCode;
using kr::game::levelForXp;
using kr::game::MatchResult;
using kr::game::matchXp;
using kr::game::reservedKey;

namespace {

// raylib's key codes (raylib.h's KeyboardKey), written out here because tests may not include raylib (rule P6).
constexpr KeyCode kKeyW = 87, kKeyA = 65, kKeyS = 83, kKeyD = 68, kKeyP = 80, kKeySpace = 32;
constexpr KeyCode kKeyRight = 262, kKeyLeft = 263, kKeyDown = 264, kKeyUp = 265, kKeyEscape = 256;
constexpr KeyCode kKeyF11 = 300, kKeyF12 = 301, kKeyQ = 81, kKeyEnter = 257;

struct Expected {
    CosmeticSlot slot;
    std::string_view name;
    uint8_t unlockLevel;
};

// D23, in catalogue order: each slot's entries by index.
constexpr std::array<Expected, 17> kD23{{
    {CosmeticSlot::Paint, "Seat", 1},
    {CosmeticSlot::Paint, "Graphite", 2},
    {CosmeticSlot::Paint, "Ivory", 3},
    {CosmeticSlot::Paint, "Lime", 4},
    {CosmeticSlot::Paint, "Cobalt", 5},
    {CosmeticSlot::Paint, "Coral", 6},
    {CosmeticSlot::Paint, "Mint", 7},
    {CosmeticSlot::Paint, "Sunflower", 8},
    {CosmeticSlot::Paint, "Plum", 9},
    {CosmeticSlot::Paint, "Silver", 10},
    {CosmeticSlot::Topper, "None", 1},
    {CosmeticSlot::Topper, "Fin", 3},
    {CosmeticSlot::Topper, "Antenna", 5},
    {CosmeticSlot::Topper, "Crest", 8},
    {CosmeticSlot::Wheels, "Standard", 1},
    {CosmeticSlot::Wheels, "Chunky", 4},
    {CosmeticSlot::Wheels, "Disc", 7},
}};

} // namespace

TEST_SUITE("game/m6-contract") {

TEST_CASE("the cosmetics catalogue is D23's, slot by slot")
{
    const auto all = cosmetics();
    REQUIRE(all.size() == kD23.size());
    for (size_t i = 0; i < all.size(); ++i) {
        CAPTURE(i);
        CHECK(all[i].slot == kD23[i].slot);
        CHECK(all[i].name == kD23[i].name);
        CHECK(all[i].unlockLevel == kD23[i].unlockLevel);
    }
}

TEST_CASE("each slot's ids run 0, 1, 2... (so unique), its unlock levels never fall, and index 0 is free at level 1")
{
    std::array<int, 3> count{};
    std::array<int, 3> lastLevel{};
    for (const Cosmetic& c : cosmetics()) {
        const auto slot = static_cast<size_t>(c.slot);
        REQUIRE(slot < count.size());
        CAPTURE(c.name);
        CHECK(c.index == count[slot]);
        if (c.index == 0) {
            CHECK(c.unlockLevel == 1);
        }
        CHECK(c.unlockLevel >= lastLevel[slot]);
        CHECK(c.unlockLevel <= 20); // reachable: levels stop at 20 (D22)
        lastLevel[slot] = c.unlockLevel;
        ++count[slot];
    }
    CHECK(count == std::array<int, 3>{10, 4, 3});
}

TEST_CASE("clampLook keeps what the level has unlocked and zeroes what is locked or unknown")
{
    const KartLook everything{9, 3, 2, 0}; // Silver, Crest, Disc: all unlocked by level 10
    CHECK(clampLook(everything, 20) == everything);
    CHECK(clampLook(everything, 10) == everything);
    CHECK(clampLook(everything, 1) == KartLook{});

    // Each slot on its own, at the edge of its unlock: Cobalt (paint 4) at level 5, Antenna (topper 2) at 5, Chunky
    // (wheels 1) at 4.
    CHECK(clampLook({4, 0, 0, 0}, 4) == KartLook{});
    CHECK(clampLook({4, 0, 0, 0}, 5) == KartLook{4, 0, 0, 0});
    CHECK(clampLook({0, 2, 0, 0}, 4) == KartLook{});
    CHECK(clampLook({0, 2, 0, 0}, 5) == KartLook{0, 2, 0, 0});
    CHECK(clampLook({0, 0, 1, 0}, 3) == KartLook{});
    CHECK(clampLook({0, 0, 1, 0}, 4) == KartLook{0, 0, 1, 0});
    CHECK(clampLook({3, 2, 1, 0}, 4) == KartLook{3, 0, 1, 0}); // locked slots go, unlocked ones stay

    // Values the catalogue does not have, even at the top level.
    CHECK(clampLook({10, 0, 0, 0}, 20) == KartLook{});
    CHECK(clampLook({0, 4, 0, 0}, 20) == KartLook{});
    CHECK(clampLook({0, 0, 3, 0}, 20) == KartLook{});
    CHECK(clampLook({255, 255, 255, 255}, 20) == KartLook{});
    CHECK(clampLook({2, 1, 1, 7}, 20) == KartLook{2, 1, 1, 0}); // reserved is always 0
}

TEST_CASE("the 14 new effects come after MatchEnd, and every effect has a length")
{
    using kr::game::kSfxCount;
    using kr::game::kSfxMilliseconds;
    using kr::game::SfxId;
    CHECK(kSfxCount == 25);
    CHECK(kSfxMilliseconds.size() == 25);
    CHECK(static_cast<int>(SfxId::ShellLob) == static_cast<int>(SfxId::MatchEnd) + 1);
    CHECK(static_cast<int>(SfxId::UiBack) == kSfxCount - 1);
    for (const uint16_t ms : kSfxMilliseconds) {
        CHECK(ms > 0);
    }
}

TEST_CASE("reservedKey holds for Escape, F11, F12, Q and Enter only")
{
    CHECK(reservedKey(kKeyEscape));
    CHECK(reservedKey(kKeyF11));
    CHECK(reservedKey(kKeyF12));
    CHECK(reservedKey(kKeyQ));     // quits from the pause menu and the results
    CHECK(reservedKey(kKeyEnter)); // plays again at the results
    CHECK_FALSE(reservedKey(kKeyW));
    CHECK_FALSE(reservedKey(kKeyP));
    CHECK_FALSE(reservedKey(kKeySpace));
    CHECK_FALSE(reservedKey(0)); // unbound
}

TEST_CASE("defaultBindings are today's mapDrive keys, and a fresh Settings holds them")
{
    const auto& keys = defaultBindings().keys;
    const auto at = [&keys](Bindable b) { return keys[static_cast<size_t>(b)]; };
    using Pair = std::array<KeyCode, 2>;
    CHECK(at(Bindable::Throttle) == Pair{kKeyW, kKeyUp});
    CHECK(at(Bindable::Brake) == Pair{kKeyS, kKeyDown});
    CHECK(at(Bindable::SteerLeft) == Pair{kKeyA, kKeyLeft});
    CHECK(at(Bindable::SteerRight) == Pair{kKeyD, kKeyRight});
    CHECK(at(Bindable::Fire) == Pair{kKeySpace, 0});
    CHECK(at(Bindable::Pause) == Pair{kKeyEscape, kKeyP});
    CHECK(kr::game::Settings{}.bindings.keys == keys);
}

TEST_CASE("matchXp: 20 for finishing, 10 a kill up to 20 kills, 30 for a win (D22)")
{
    CHECK(matchXp(MatchResult{}) == 0);
    CHECK(matchXp({.kills = 0, .finished = true}) == 20);
    CHECK(matchXp({.kills = 3, .finished = true}) == 50);
    CHECK(matchXp({.kills = 3, .finished = true, .won = true}) == 80);
    CHECK(matchXp({.kills = 20, .finished = true}) == 220);
    CHECK(matchXp({.kills = 25, .finished = true, .won = true}) == 250); // kills cap at 20
    CHECK(matchXp({.kills = -4, .finished = true}) == 20);               // never below the finish
}

TEST_CASE("levelForXp: level L needs 50 L (L - 1) XP, from 1 to 20 (D22)")
{
    CHECK(levelForXp(0) == 1);
    CHECK(levelForXp(99) == 1);
    CHECK(levelForXp(100) == 2);
    CHECK(levelForXp(299) == 2);
    CHECK(levelForXp(300) == 3);
    CHECK(levelForXp(599) == 3);
    CHECK(levelForXp(600) == 4);
    CHECK(levelForXp(18999) == 19);
    CHECK(levelForXp(19000) == 20);
    CHECK(levelForXp(std::numeric_limits<uint32_t>::max()) == 20);
}

TEST_CASE("PracticeSetup defaults to Lava Isle (v1.1 P0-4), 8 karts, normal bots, 3 minutes")
{
    const kr::game::PracticeSetup setup;
    CHECK(static_cast<int>(setup.arena) == 1);
    CHECK(setup.karts == 8);
    CHECK(setup.level == kr::sim::BotLevel::Normal);
    CHECK(setup.matchSeconds == 180);
}

} // TEST_SUITE("game/m6-contract")
