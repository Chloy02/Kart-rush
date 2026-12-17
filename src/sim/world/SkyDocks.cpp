// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Sky Docks (M6 D8), drawn for this project, traced from nothing: a railed 30 m hub with a drivable mound in its
// middle (v1.1 P1-3), and four 20 x 24 m docks with open edges, each joined to the hub by a railed 10 m bridge (M6 FX4:
// 6 m before), all at y 0 over a void; a dock's near edge is railed either side of its bridge (M7). A figure-eight
// (v1.1 P1-1): two railed L-shaped wharves join the far halves of the north and east docks and of the south and west
// ones, so every dock has a second ground exit. Two pads throw a kart across the loops, from the north dock to the west
// one and from the south dock to the east one; a teleporter at the far end of the west dock exits on the east dock, and
// the other way round. Every part is a box but the mound: the decks, the rails, and the plinths that the deck props
// stand on (D9). Two-fold symmetric about the vertical through the origin; 54 bodies.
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

// The side of its axis on which a dock meets its wharf, in its own frame: east (+x) on N and S, west on E and W.
[[nodiscard]] float wharfSide(Dock d)
{
    return d == Dock::North || d == Dock::South ? 1.0f : -1.0f;
}

// In the north dock's frame (P1-4: every spawn at least 6.2 m from an open edge, the swept U-turn width at 10 m/s, and
// 12 m from pad landings and teleporter exits, which all fall on the east and west docks). Two on the dock, either side
// of its axis, facing the bridge's mouth (0, 25): from (3.5, 40), -(pi - atan(3.5 / 15)).
constexpr Vec3 kSpawnLocal{3.5f, 0.0f, 40.0f};
constexpr float kSpawnYawLocal = -2.91236072f;
// And two on the north-east wharf's middle line, facing along it towards the east dock (yaw pi / 2, then pi).
constexpr Vec3 kWharfSpawnA{20.0f, 0.0f, kDockFar - 0.5f * kWharfWidth},
    kWharfSpawnB{kDockFar - 0.5f * kWharfWidth, 0.0f, 30.0f};
// The north dock's west side, by the bridge (v1.1: D8's east one mirrored across the axis, away from the wharf): M6
// FX6, 3 m wide and 1.5 m clear of the 10 m bridge's mouth (x -5), so a kart leaving the bridge along its rail does not
// roll onto it.
constexpr Vec3 kPadLo{-9.5f, 0.0f, 28.0f}, kPadHi{-6.5f, 2.0f, 32.0f};
// 1.8 s of flight to the west dock's middle without drag; the kart's drag makes it about 1.7 s and 31 m west, still
// 4 m inside that dock's edges.
constexpr Vec3 kPadLaunch{-16.5f, 15.5f, -17.0f};
constexpr Vec3 kGateLo{-2.0f, 0.0f, 44.0f}, kGateHi{2.0f, 3.0f, 48.0f}; // a teleporter, at the dock's far end
// 14 m short of the gate, facing the hub (P1-4: 39 before, among the spawns of M6).
constexpr Vec3 kGateExit{0.0f, 0.0f, 30.0f};
constexpr float kPlinth = 1.0f; // the height of the lamps' plinths: above a kart's chassis

// The hub's mound (P1-3): a square pyramid, four faces of atan(1 / 6), 9.5 degrees. Each face is a one-quad grid whose
// second triangle continues the face's plane down into the hub's deck, where nothing meets it: the north face's corners
// (6, 0, 6) and (-6, 0, 6), its apex, and (0, -1, 12) on the deck's underside.
[[nodiscard]] MeshPart mound()
{
    MeshPart m;
    for (const Dock d : kDocks) {
        Grid g;
        g.origin = onDock(d, {kMoundHalf, 0.0f, kMoundHalf});
        g.du = onDock(d, {-kMoundHalf, kMoundHeight, -kMoundHalf}); // to the apex: the face's triangle (i + j even)
        g.dv = onDock(d, {-kMoundHalf, -kMoundHeight, kMoundHalf});
        g.nu = g.nv = 1;
        g.normal = {0.0f, 1.0f, 0.0f};
        m.grids.push_back(g);
    }
    return m;
}

// The north-east wharf, in the north dock's frame (the south-west one is it on the south dock): its two decks and the
// rails along both sides, just inside its edges.
void addWharf(ArenaDef& a, Dock d, float railY, float halfRail, float deckY, float halfDeck)
{
    const float halfW = 0.5f * kWharfWidth, mid = kDockFar - halfW;
    const float armA = 0.5f * (kWharfInner - kDockHalfWidth), armB = 0.5f * (kDockFar - kDockHalfWidth);
    a.parts.emplace_back(boxOn(d, {kDockHalfWidth + armA, deckY, mid}, {armA, halfDeck, halfW}));
    a.parts.emplace_back(boxOn(d, {mid, deckY, kDockHalfWidth + armB}, {halfW, halfDeck, armB}));
    a.parts.emplace_back(boxOn(d, {kDockHalfWidth + armB, railY, kDockFar - halfRail}, {armB, railY, halfRail}));
    a.parts.emplace_back(boxOn(d, {kDockFar - halfRail, railY, kDockHalfWidth + armB}, {halfRail, railY, armB}));
    a.parts.emplace_back( // the inner corner: on to the far side of the other inner rail
        boxOn(d, {kDockHalfWidth + armA + halfRail, railY, kWharfInner + halfRail},
              {armA + halfRail, railY, halfRail}));
    a.parts.emplace_back(boxOn(d, {kWharfInner + halfRail, railY, kDockHalfWidth + armA}, {halfRail, railY, armA}));
}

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
    a.parts.emplace_back(mound()); // P1-3: M6's 4 x 4 x 1 m block left a 12.75 m ring round it, under a U-turn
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
        a.parts.emplace_back(boxOn(d, {13.75f, plinthY, 13.75f}, {0.75f, plinthY, 0.75f})); // a hub corner's lamp
        // The dock's long side on the wharf's side, from its near end to the wharf: railed, so the loop that runs from
        // the wharf to the bridge never skirts a kill edge, and the void inside each loop is railed all round.
        const float sideHalf = 0.5f * (kWharfInner - kDockNear);
        a.parts.emplace_back(boxOn(d, {wharfSide(d) * (kDockHalfWidth - halfRail), railY, kDockNear + sideHalf},
                                   {halfRail, railY, sideHalf}));
    }
    // P1-2: no cargo blocks; the nook beside each was the last open bot trap.
    for (const Dock d : {Dock::North, Dock::South}) {
        addWharf(a, d, railY, halfRail, deckY, halfDeck);
    }
}

// Seats alternate across the layout, each with its twin a half turn away next: the north and south docks, the two
// wharves, then the docks' other side and the wharves' other arm. So two karts start opposite, and four in four places.
void addSpawns(ArenaDef& a)
{
    const std::array<SpawnPoint, 4> local{{{kSpawnLocal, kSpawnYawLocal},
                                           {kWharfSpawnA, core::kHalfPi},
                                           {{-kSpawnLocal.x, 0.0f, kSpawnLocal.z}, -kSpawnYawLocal},
                                           {kWharfSpawnB, core::kPi}}};
    for (std::size_t seat = 0; seat < a.spawns.size(); ++seat) {
        const Dock d = seat % 2 == 0 ? Dock::North : Dock::South;
        a.spawns[seat] = {onDock(d, local[seat / 2].ground), local[seat / 2].yawRad + dockYaw(d)};
    }
}

// 16 in two tiers (P1-5): four on the hub, round its mound; on each dock a safe box on its axis, 10 m from the void,
// and a risk box at its open tip, 3 m from the end, on the wharf's side, so a kart that takes it drives on, not
// round (on the open side, bots were stranded turning between two edges); two on each wharf's middle line, one per arm.
void addLoot(ArenaDef& a)
{
    a.lootPoints = {{7.0f, 0.0f, 7.0f}, {-7.0f, 0.0f, -7.0f}, {7.0f, 0.0f, -7.0f}, {-7.0f, 0.0f, 7.0f}};
    for (const Dock d : kDocks) {
        a.lootPoints.push_back(onDock(d, {0.0f, 0.0f, 36.0f}));
        a.lootPoints.push_back(onDock(d, {6.0f * wharfSide(d), 0.0f, kDockFar - 3.0f})); // on to the wharf from it
    }
    const float mid = kDockFar - 0.5f * kWharfWidth;
    for (const Dock d : {Dock::North, Dock::South}) {
        a.lootPoints.push_back(onDock(d, {30.0f, 0.0f, mid}));
        a.lootPoints.push_back(onDock(d, {mid, 0.0f, 20.0f}));
    }
}

void addFeatures(ArenaDef& a)
{
    a.features.hazards.push_back(
        {{-kVoidHalf, kVoidBottom, -kVoidHalf}, {kVoidHalf, kVoidTop, kVoidHalf}, HazardKind::Void});
    for (const Dock d :
         {Dock::North, Dock::South}) { // across the loops, to the next dock anticlockwise: N to W, S to E
        const Corners c = cornersOn(d, kPadLo, kPadHi);
        a.features.pads.push_back({c.min, c.max, onDock(d, kPadLaunch)});
    }
    for (const Dock d : {Dock::West, Dock::East}) { // each exits on the other dock, facing the hub (local yaw pi)
        const Dock other = d == Dock::West ? Dock::East : Dock::West;
        const Corners c = cornersOn(d, kGateLo, kGateHi);
        a.features.teleporters.push_back({c.min, c.max, onDock(other, kGateExit), core::kPi + dockYaw(other)});
    }
}

// Visual only (D9). On the decks each stands on a plinth (addParts), so a kart meets the box and never drives through
// the prop; the rest hang in the void: rocks under the decks, buoys off the docks' near halves (v1.1: no cargo blocks,
// so no crates or barrels).
void addProps(ArenaDef& a)
{
    a.props.push_back({PropKind::Rock, {5.0f, -7.0f, 5.0f}, 0.0f, 4.0f});
    a.props.push_back({PropKind::Rock, {-5.0f, -7.0f, -5.0f}, core::kPi, 4.0f});
    for (const Dock d : kDocks) {
        const float yaw = dockYaw(d);
        a.props.push_back({PropKind::Lamp, onDock(d, {13.75f, kPlinth, 13.75f}), yaw - 0.75f * core::kPi, 1.0f});
        a.props.push_back({PropKind::Rock, onDock(d, {0.0f, -7.0f, 42.0f}), yaw + 0.5f, 4.0f});
        a.props.push_back({PropKind::Buoy, onDock(d, {-13.0f, -1.5f, 33.0f}), yaw, 1.0f});
        a.props.push_back({PropKind::Buoy, onDock(d, {13.0f, -1.5f, 33.0f}), yaw, 1.0f});
    }
}

} // namespace

ArenaDef skyDocks()
{
    // The yaws are sums that round: the guard makes them the same bits whatever MXCSR the caller's thread was left in.
    const core::ScopedSimFpState fpState;
    ArenaDef a;
    a.name = "sky-docks";
    a.arenaDriving = true;
    addParts(a);
    addSpawns(a);
    addLoot(a);
    addFeatures(a);
    addProps(a);
    return a;
}

} // namespace kr::sim
