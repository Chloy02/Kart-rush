// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Sky Docks (M6 D8), drawn for this project, traced from nothing: a railed 30 m hub with a block in its middle, and
// four 20 x 24 m docks with open edges, each joined to the hub by a railed 10 m bridge (M6 FX4: 6 m before), all at y
// 0 over a void; a dock's near edge is railed either side of its bridge (M7), the rest open. Two pads throw a kart from
// the north dock to the east one and from the south dock to the west one; a teleporter at the far end of the west dock
// exits on the east dock, and the other way round. Everything is a box: the decks, the rails, and the plinths and cargo
// blocks that the deck props stand on (D9). Two-fold symmetric about the vertical through the origin; 42 bodies.
#include "sim/world/SkyDocks.hpp"

#include "core/FpEnv.hpp"
#include "core/MathUtil.hpp"
#include "sim/world/Arenas.hpp"

#include <algorithm>
#include <array>
#include <cstddef>

namespace kr::sim {

namespace {

using namespace sky;
using core::Vec3;

// The yaw of dock d's frame: its quarter turns.
[[nodiscard]] float dockYaw(Dock d)
{
    return core::kHalfPi * static_cast<float>(d);
}

// A box given by its centre and half extents in the north dock's frame, on dock d (a quarter turn swaps x and z).
[[nodiscard]] BoxPart boxOn(Dock d, Vec3 centre, Vec3 half)
{
    const bool quarter = d == Dock::East || d == Dock::West;
    return {onDock(d, centre), quarter ? Vec3{half.z, half.y, half.x} : half};
}

// The corners lo and hi of a box in the north dock's frame, on dock d, as min and max.
struct Corners {
    Vec3 min, max;
};
[[nodiscard]] Corners cornersOn(Dock d, Vec3 lo, Vec3 hi)
{
    const Vec3 a = onDock(d, lo), b = onDock(d, hi);
    return {{std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)},
            {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)}};
}

// The cargo block's side of a dock's axis: west on N and S, east on E and W, so it is never under a pad's flight. It
// stands in that corner of the dock's near end, flush with both open edges (M6 FX3): 2 m off them, it left a pocket
// between itself and the void too narrow for a kart to turn in, where bots were stranded and fell.
[[nodiscard]] float cargoX(Dock d)
{
    return d == Dock::North || d == Dock::South ? -9.0f : 9.0f;
}
constexpr float kCargoZ = 26.5f; // the block's middle along the dock: from its near end, 3 m deep

// In the north dock's frame. A spawn faces the bridge's mouth (0, 25): from (5, 42), -(pi - atan(5 / 17)).
constexpr Vec3 kSpawnLocal{5.0f, 0.0f, 42.0f};
constexpr float kSpawnYawLocal = -2.855541212f;
// The north dock's east side, by the bridge: M6 FX6, 3 m wide and 1.5 m clear of the 10 m bridge's mouth (x 5), so a
// kart leaving the bridge along its rail does not roll onto it.
constexpr Vec3 kPadLo{6.5f, 0.0f, 28.0f}, kPadHi{9.5f, 2.0f, 32.0f};
// 1.8 s of flight to the east dock's middle without drag; the kart's drag makes it about 1.7 s and 31 m east, still
// 4 m inside that dock's edges.
constexpr Vec3 kPadLaunch{16.5f, 15.5f, -17.0f};
constexpr Vec3 kGateLo{-2.0f, 0.0f, 44.0f}, kGateHi{2.0f, 3.0f, 48.0f}; // a teleporter, at the dock's far end
constexpr Vec3 kGateExit{0.0f, 0.0f, 39.0f};                            // 5 m short of the gate, facing the hub
constexpr float kPlinth = 1.0f; // the height of the plinths and cargo blocks: above a kart's chassis

void addParts(ArenaDef& a)
{
    const float railY = 0.5f * kRailHeight, halfRail = 0.5f * kRailThick;
    const float deckY = -0.5f * kDeckThick, halfDeck = 0.5f * kDeckThick, plinthY = 0.5f * kPlinth;
    const float bridgeMid = 0.5f * (kHubHalf + kDockNear), bridgeHalf = 0.5f * (kDockNear - kHubHalf);
    // The hub's rails run from the bridges' rails to the corners, just inside the hub's edge.
    const float hubRailX0 = kBridgeHalfWidth - kRailThick;
    const float hubRailMid = 0.5f * (hubRailX0 + kHubHalf), hubRailHalf = 0.5f * (kHubHalf - hubRailX0);
    const float dockRailMid = 0.5f * (hubRailX0 + kDockHalfWidth), dockRailHalf = 0.5f * (kDockHalfWidth - hubRailX0);

    a.parts.emplace_back(BoxPart{{0.0f, deckY, 0.0f}, {kHubHalf, halfDeck, kHubHalf}});
    a.parts.emplace_back(BoxPart{{0.0f, plinthY, 0.0f}, {2.0f, plinthY, 2.0f}}); // the hub's block
    for (const Dock d : kDocks) {
        a.parts.emplace_back(boxOn(d, {0.0f, deckY, bridgeMid}, {kBridgeHalfWidth, halfDeck, bridgeHalf}));
        for (const float side : {-1.0f, 1.0f}) {
            a.parts.emplace_back(
                boxOn(d, {side * (kBridgeHalfWidth - halfRail), railY, bridgeMid}, {halfRail, railY, bridgeHalf}));
        }
        a.parts.emplace_back(boxOn(d, {0.0f, deckY, 0.5f * (kDockNear + kDockFar)},
                                   {kDockHalfWidth, halfDeck, 0.5f * (kDockFar - kDockNear)}));
        for (const float side : {-1.0f, 1.0f}) {
            a.parts.emplace_back(
                boxOn(d, {side * hubRailMid, railY, kHubHalf - halfRail}, {hubRailHalf, railY, halfRail}));
            // M7: the dock's near edge beside the bridge, railed from the bridge's rail to the corner. Open, it left a
            // 5 m strip by the mouth, void on the hub side, where bots turning for the mouth were stranded.
            a.parts.emplace_back(
                boxOn(d, {side * dockRailMid, railY, kDockNear + halfRail}, {dockRailHalf, railY, halfRail}));
        }
        a.parts.emplace_back(boxOn(d, {13.75f, plinthY, 13.75f}, {0.75f, plinthY, 0.75f}));   // a hub corner's lamp
        a.parts.emplace_back(boxOn(d, {cargoX(d), plinthY, kCargoZ}, {1.0f, plinthY, 1.5f})); // the dock's cargo
    }
}

// Seats alternate across the layout (N, S, E, W, then again), so two karts start on opposite docks and four on four.
void addSpawns(ArenaDef& a)
{
    constexpr std::array<Dock, 4> kSeatDocks{Dock::North, Dock::South, Dock::East, Dock::West};
    for (std::size_t seat = 0; seat < a.spawns.size(); ++seat) {
        const Dock d = kSeatDocks[seat % 4];
        const float side = seat < 4 ? 1.0f : -1.0f;
        a.spawns[seat] = {onDock(d, {side * kSpawnLocal.x, 0.0f, kSpawnLocal.z}), side * kSpawnYawLocal + dockYaw(d)};
    }
}

// 12 (D8): four on the hub, around its block, and two on each dock, either side of its middle.
void addLoot(ArenaDef& a)
{
    a.lootPoints = {{7.0f, 0.0f, 7.0f}, {-7.0f, 0.0f, -7.0f}, {7.0f, 0.0f, -7.0f}, {-7.0f, 0.0f, 7.0f}};
    for (const Dock d : kDocks) {
        a.lootPoints.push_back(onDock(d, {-6.0f, 0.0f, 35.0f}));
        a.lootPoints.push_back(onDock(d, {6.0f, 0.0f, 35.0f}));
    }
}

void addFeatures(ArenaDef& a)
{
    a.features.hazards.push_back(
        {{-kVoidHalf, kVoidBottom, -kVoidHalf}, {kVoidHalf, kVoidTop, kVoidHalf}, HazardKind::Void});
    for (const Dock d : {Dock::North, Dock::South}) { // to the next dock clockwise: N to E, S to W
        const Corners c = cornersOn(d, kPadLo, kPadHi);
        a.features.pads.push_back({c.min, c.max, onDock(d, kPadLaunch)});
    }
    for (const Dock d : {Dock::West, Dock::East}) { // each exits on the other dock, facing the hub (local yaw pi)
        const Dock other = d == Dock::West ? Dock::East : Dock::West;
        const Corners c = cornersOn(d, kGateLo, kGateHi);
        a.features.teleporters.push_back({c.min, c.max, onDock(other, kGateExit), core::kPi + dockYaw(other)});
    }
}

// Visual only (D9). On the decks each stands on a plinth or a cargo block (addParts), so a kart meets the box and never
// drives through the prop; the rest hang in the void: rocks under the decks, buoys off the docks' open sides.
void addProps(ArenaDef& a)
{
    a.props.push_back({PropKind::Pillar, {1.0f, kPlinth, 1.0f}, 0.0f, 1.0f});
    a.props.push_back({PropKind::Pillar, {-1.0f, kPlinth, -1.0f}, core::kPi, 1.0f});
    a.props.push_back({PropKind::Rock, {5.0f, -7.0f, 5.0f}, 0.0f, 4.0f});
    a.props.push_back({PropKind::Rock, {-5.0f, -7.0f, -5.0f}, core::kPi, 4.0f});
    for (const Dock d : kDocks) {
        const float yaw = dockYaw(d);
        a.props.push_back({PropKind::Lamp, onDock(d, {13.75f, kPlinth, 13.75f}), yaw - 0.75f * core::kPi, 1.0f});
        a.props.push_back({PropKind::Crate, onDock(d, {cargoX(d), kPlinth, kCargoZ - 0.75f}), yaw + 0.3f, 1.0f});
        a.props.push_back({PropKind::Barrel, onDock(d, {cargoX(d), kPlinth, kCargoZ + 0.75f}), yaw, 1.0f});
        a.props.push_back({PropKind::Rock, onDock(d, {0.0f, -7.0f, 37.0f}), yaw + 0.5f, 4.0f});
        a.props.push_back({PropKind::Buoy, onDock(d, {-13.0f, -1.5f, 37.0f}), yaw, 1.0f});
        a.props.push_back({PropKind::Buoy, onDock(d, {13.0f, -1.5f, 37.0f}), yaw, 1.0f});
    }
}

} // namespace

ArenaDef skyDocks()
{
    // The yaws are sums that round: the guard makes them the same bits whatever MXCSR the caller's thread was left in.
    const core::ScopedSimFpState fpState;
    ArenaDef a;
    a.name = "sky-docks";
    addParts(a);
    addSpawns(a);
    addLoot(a);
    addFeatures(a);
    addProps(a);
    return a;
}

} // namespace kr::sim
